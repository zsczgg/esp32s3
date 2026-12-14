#include "audio_port.h"

#include <Arduino.h>
#include <Wire.h>
#include <LittleFS.h>
#include <driver/i2s.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <math.h>

// ============================================================
// LCDWiki ES3C28P 原厂音频引脚（与 LCD/触摸零冲突）
// ============================================================
#define PIN_AUDIO_MCLK  4
#define PIN_AUDIO_BCLK  5
#define PIN_AUDIO_WS    7
#define PIN_AUDIO_DOUT  8
#define PIN_AUDIO_PA    1     // FM8002E 功放使能：低电平开启，高电平关闭静音
#define ES8311_ADDR     0x18
#define AUDIO_I2S_PORT  I2S_NUM_0
#define AUDIO_SR        16000

static bool          s_audioReady = false;
static volatile bool s_enabled    = true;
static volatile uint8_t s_volPct  = 70;
static QueueHandle_t s_queue      = nullptr;

static bool es_write(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(ES8311_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return (Wire.endTransmission() == 0);
}

static void pa_enable(bool on) {
    // 低电平开启功放，高电平关闭（彻底消除待机电流声）
    digitalWrite(PIN_AUDIO_PA, on ? LOW : HIGH);
}

static void es8311_apply_vol(uint8_t pct) {
    if (!s_audioReady) return;
    if (pct > 85) pct = 85;  // 硬件上限 85%，防止 USB 供电掉压 BROWNOUT
    uint8_t regVal = (pct == 0) ? 0x00 : (uint8_t)(0x88 + (uint32_t)pct * (0xBF - 0x88) / 100);
    es_write(0x32, regVal);
}

static bool es8311_init_hw() {
    Wire.begin(16, 15, 400000);
    delay(20);

    // 探测 0x18 是否在线
    Wire.beginTransmission(ES8311_ADDR);
    if (Wire.endTransmission() != 0) {
        Serial.println("[AUDIO] I2C 未发现 ES8311 (0x18)");
        return false;
    }

    // ES8311 软复位 + 16kHz 16-bit I2S Slave 播放配置（MCLK=256*Fs）
    es_write(0x00, 0x1F);
    delay(15);
    es_write(0x00, 0x80);
    es_write(0x01, 0x3F);  // 开启 MCLK/BCLK/DAC 时钟
    es_write(0x02, 0x00);  // MCLK 不分频
    es_write(0x03, 0x10);  // ADC OSR=64
    es_write(0x04, 0x10);  // DAC OSR=64
    es_write(0x05, 0x00);  // div=1
    es_write(0x06, 0x03);  // BCLK div=4
    es_write(0x07, 0x00);
    es_write(0x08, 0xFF);  // LRCK div=256
    es_write(0x09, 0x0C);  // SDPIN: I2S 16-bit
    es_write(0x0A, 0x0C);  // SDPOUT: I2S 16-bit
    es_write(0x0D, 0x01);  // 上电模拟偏置
    es_write(0x0E, 0x02);  // 使能模拟模块
    es_write(0x12, 0x00);  // 使能 DAC
    es_write(0x13, 0x10);  // 使能输出驱动
    es_write(0x14, 0x1A);
    es_write(0x31, 0x00);  // 取消 DAC 静音
    es_write(0x37, 0x08);  // DAC 斜坡控制防爆音
    return true;
}

static bool i2s_init_hw() {
    i2s_config_t cfg = {};
    cfg.mode                 = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    cfg.sample_rate          = AUDIO_SR;
    cfg.bits_per_sample      = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format       = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count        = 6;
    cfg.dma_buf_len          = 256;
    cfg.use_apll             = false;
    cfg.tx_desc_auto_clear   = true;
    cfg.fixed_mclk           = AUDIO_SR * 256;

    if (i2s_driver_install(AUDIO_I2S_PORT, &cfg, 0, nullptr) != ESP_OK) {
        Serial.println("[AUDIO] i2s_driver_install 失败");
        return false;
    }
    i2s_pin_config_t pins = {};
    pins.mck_io_num   = PIN_AUDIO_MCLK;
    pins.bck_io_num   = PIN_AUDIO_BCLK;
    pins.ws_io_num    = PIN_AUDIO_WS;
    pins.data_out_num = PIN_AUDIO_DOUT;
    pins.data_in_num  = I2S_PIN_NO_CHANGE;
    if (i2s_set_pin(AUDIO_I2S_PORT, &pins) != ESP_OK) {
        Serial.println("[AUDIO] i2s_set_pin 失败");
        return false;
    }
    i2s_zero_dma_buffer(AUDIO_I2S_PORT);
    return true;
}

// 实时合成一段柔和正弦提示音（支持双音和弦，零 Flash 占用）
static void playTone(float freqHz, int durationMs, float amp = 0.25f) {
    const int totalSamples = (AUDIO_SR * durationMs) / 1000;
    int16_t stereo[256];  // 128 帧立体声
    float gain = amp * (s_volPct / 100.0f);
    int idx = 0;
    while (idx < totalSamples) {
        int frames = (totalSamples - idx < 128) ? (totalSamples - idx) : 128;
        for (int i = 0; i < frames; i++) {
            int n = idx + i;
            // 首尾 10ms 淡入淡出防爆破音
            float env = 1.0f;
            if (n < 160) env = n / 160.0f;
            else if (totalSamples - n < 160) env = (totalSamples - n) / 160.0f;
            int16_t s = (int16_t)(sinf(2.0f * 3.1415926f * freqHz * n / AUDIO_SR) * 28000.0f * gain * env);
            stereo[i * 2]     = s;
            stereo[i * 2 + 1] = s;
        }
        size_t bw = 0;
        i2s_write(AUDIO_I2S_PORT, stereo, frames * 4, &bw, portMAX_DELAY);
        idx += frames;
    }
}

static const char* voiceFileFor(VoiceId id) {
    switch (id) {
        case VOICE_READY:     return "/audio/01_ready.wav";
        case VOICE_WIFI_OK:   return "/audio/02_wifi_ok.wav";
        case VOICE_WIFI_LOST: return "/audio/03_wifi_lost.wav";
        case VOICE_BLE_CONN:  return "/audio/04_ble_conn.wav";
        case VOICE_BLE_DISC:  return "/audio/05_ble_disc.wav";
        case VOICE_NEW_JOB:   return "/audio/06_new_job.wav";
        case VOICE_PC_OK:     return "/audio/07_pc_ok.wav";
        case VOICE_CLOUD_OK:  return "/audio/08_cloud_ok.wav";
        case VOICE_LOCAL_OK:  return "/audio/09_local_ok.wav";
        case VOICE_FAIL:      return "/audio/10_fail.wav";
        case VOICE_RESEND_OK: return "/audio/11_resend_ok.wav";
        case VOICE_TEST:      return "/audio/12_test.wav";
        default:              return nullptr;
    }
}

static bool playWavFile(const char* path) {
    if (!path || !LittleFS.exists(path)) return false;
    File f = LittleFS.open(path, FILE_READ);
    if (!f) return false;

    // 跳过标准 44 字节 WAV 头
    if (f.size() <= 44) { f.close(); return false; }
    f.seek(44);

    int16_t mono[256];
    int16_t stereo[512];
    float scale = (s_volPct / 100.0f) * 0.9f;

    while (f.available()) {
        int nBytes = f.read((uint8_t*)mono, sizeof(mono));
        if (nBytes <= 0) break;
        int samples = nBytes / 2;
        for (int i = 0; i < samples; i++) {
            int16_t v = (int16_t)(mono[i] * scale);
            stereo[i * 2]     = v;
            stereo[i * 2 + 1] = v;
        }
        size_t bw = 0;
        i2s_write(AUDIO_I2S_PORT, stereo, samples * 4, &bw, portMAX_DELAY);
    }
    f.close();
    return true;
}

static void audioTask(void* arg) {
    (void)arg;
    VoiceId id = VOICE_NONE;
    for (;;) {
        if (xQueueReceive(s_queue, &id, portMAX_DELAY) != pdTRUE) continue;
        if (!s_audioReady || !s_enabled || s_volPct == 0) continue;

        pa_enable(true);
        vTaskDelay(pdMS_TO_TICKS(25));  // 等功放平稳上电

        if (id == VOICE_BEEP_OK) {
            playTone(880.0f, 90, 0.25f);
            playTone(1318.5f, 130, 0.25f);
        } else if (id == VOICE_BEEP_ERR) {
            playTone(340.0f, 120, 0.25f);
            vTaskDelay(pdMS_TO_TICKS(50));
            playTone(280.0f, 160, 0.25f);
        } else {
            const char* path = voiceFileFor(id);
            if (!playWavFile(path)) {
                // 若语音文件尚未上传，自动降级为清脆提示音
                playTone(1046.5f, 100, 0.22f);
            }
        }

        i2s_zero_dma_buffer(AUDIO_I2S_PORT);
        // 如果队列里没有紧接着的下一条语音，300ms 后关闭功放省电消噪
        if (uxQueueMessagesWaiting(s_queue) == 0) {
            vTaskDelay(pdMS_TO_TICKS(260));
            if (uxQueueMessagesWaiting(s_queue) == 0) pa_enable(false);
        }
    }
}

bool audio_init() {
    pinMode(PIN_AUDIO_PA, OUTPUT);
    pa_enable(false);

    if (!i2s_init_hw()) return false;
    if (!es8311_init_hw()) return false;

    s_audioReady = true;
    es8311_apply_vol(s_volPct);

    s_queue = xQueueCreate(6, sizeof(VoiceId));
#if CONFIG_FREERTOS_UNICORE
    xTaskCreate(audioTask, "audio_tx", 4096, nullptr, 1, nullptr);
#else
    xTaskCreatePinnedToCore(audioTask, "audio_tx", 4096, nullptr, 1, nullptr, 0);
#endif
    Serial.println("[AUDIO] ES8311 + FM8002E 语音引擎就绪");
    return true;
}

void audio_set_enabled(bool on) { s_enabled = on; }
bool audio_get_enabled()        { return s_enabled; }

void audio_set_volume(uint8_t pct) {
    if (pct > 100) pct = 100;
    s_volPct = pct;
    es8311_apply_vol(pct);
}
uint8_t audio_get_volume() { return s_volPct; }

void audio_play(VoiceId id) {
    if (!s_audioReady || !s_queue || !s_enabled || id == VOICE_NONE) return;
    // 若队列已满，丢弃最旧一条防堆积复读
    if (uxQueueSpacesAvailable(s_queue) == 0) {
        VoiceId drop;
        xQueueReceive(s_queue, &drop, 0);
    }
    xQueueSend(s_queue, &id, 0);
}

void audio_beep_test() {
    audio_play(VOICE_BEEP_OK);
}
