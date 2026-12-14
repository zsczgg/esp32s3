/**
 * 扬声器语音播报驱动（LCDWiki ES3C28P：ES8311 Codec + FM8002E 功放 + I2S DMA）
 * 独立后台音频任务异步播放，绝不阻塞 BLE / HTTP / LVGL。
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum VoiceId : uint8_t {
    VOICE_NONE      = 0,
    VOICE_READY     = 1,   // 云打印盒已就绪
    VOICE_WIFI_OK   = 2,   // 网络已连接
    VOICE_WIFI_LOST = 3,   // 网络已断开
    VOICE_BLE_CONN  = 4,   // 手机已连接
    VOICE_BLE_DISC  = 5,   // 蓝牙已断开
    VOICE_NEW_JOB   = 6,   // 收到新面单
    VOICE_PC_OK     = 7,   // 面单已发送至电脑
    VOICE_CLOUD_OK  = 8,   // 面单已存入云端
    VOICE_LOCAL_OK  = 9,   // 面单已暂存本机
    VOICE_FAIL      = 10,  // 发送失败，请检查网络
    VOICE_RESEND_OK = 11,  // 暂存面单已全部补发
    VOICE_TEST      = 12,  // 语音播报正常
    VOICE_BEEP_OK   = 20,  // 清脆提示音（叮咚）
    VOICE_BEEP_ERR  = 21,  // 警告提示音（嘟嘟）
};

bool    audio_init();
void    audio_set_enabled(bool on);
bool    audio_get_enabled();
void    audio_set_volume(uint8_t pct);   // 0~100（内部限幅 85% 防 USB 掉压）
uint8_t audio_get_volume();

// 非阻塞入队播放（可从任意核调用）
void    audio_play(VoiceId id);
void    audio_beep_test();
