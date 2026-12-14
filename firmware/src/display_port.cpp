#include "display_port.h"
#include <Preferences.h>
#include "board_profile.h"

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <lvgl.h>

// ============================================================
// 面板 / 触摸类按 board_profile.h 选
// ============================================================
#if defined(LCD_DRV_ILI9341)
  using PanelT = lgfx::Panel_ILI9341;
#elif defined(LCD_DRV_ST7796)
  using PanelT = lgfx::Panel_ST7796;
#elif defined(LCD_DRV_ST7789)
  using PanelT = lgfx::Panel_ST7789;
#else
  #error "board_profile.h 里没选屏驱动（LCD_DRV_xxx）"
#endif

#if defined(TOUCH_XPT2046)
  using TouchT = lgfx::Touch_XPT2046;
  #define TOUCH_KIND "XPT2046(电阻)"
#elif defined(TOUCH_CST816)
  using TouchT = lgfx::Touch_CST816S;
  #define TOUCH_KIND "CST816S(电容)"
#elif defined(TOUCH_GT911)
  using TouchT = lgfx::Touch_GT911;
  #define TOUCH_KIND "GT911(电容)"
#elif defined(TOUCH_FT5X06)
  using TouchT = lgfx::Touch_FT5x06;
  #define TOUCH_KIND "FT6236/6336(电容)"
#else
  #define TOUCH_KIND "无"
#endif

class Lcd : public lgfx::LGFX_Device {
    lgfx::Bus_SPI  _bus;
    PanelT         _panel;
#if PIN_LCD_BL >= 0 && !defined(LCD_BL_PLAIN)
    lgfx::Light_PWM _light;      // PWM 调光
#endif
#if HAS_TOUCH
    TouchT         _touch;
#endif

public:
    Lcd() {
        // ---- SPI 总线 ----
        {
            auto c = _bus.config();
            c.spi_host    = SPI2_HOST;      // 屏固定用 SPI2，避开 flash 的 SPI0/1
            c.spi_mode    = 0;
            c.freq_write  = LCD_SPI_HZ;
            c.freq_read   = 16000000;
            c.spi_3wire   = (PIN_LCD_MISO < 0);   // 有 MISO 就走 4 线
            c.use_lock    = true;
            c.dma_channel = SPI_DMA_CH_AUTO;
            c.pin_sclk    = PIN_LCD_SCLK;
            c.pin_mosi    = PIN_LCD_MOSI;
            c.pin_miso    = PIN_LCD_MISO;
            c.pin_dc      = PIN_LCD_DC;
            _bus.config(c);
            _panel.setBus(&_bus);
        }

        // ---- 屏 ----
        {
            auto c = _panel.config();
            c.pin_cs           = PIN_LCD_CS;
            c.pin_rst          = PIN_LCD_RST;
            c.pin_busy         = -1;
            c.panel_width      = LCD_W;
            c.panel_height     = LCD_H;
            c.offset_x         = 0;
            c.offset_y         = 0;
            c.offset_rotation  = 0;
            c.dummy_read_pixel = 8;
            c.dummy_read_bits  = 1;
            c.readable         = false;   // 只写不读，省掉上电读 ID 那一步（读不到会拖慢甚至判失败）
            c.invert           = LCD_INVERT_COLOR;
            c.rgb_order        = LCD_RGB_ORDER;
            c.dlen_16bit       = false;
            c.bus_shared       = true;
            _panel.config(c);
        }

        // ---- 背光 ----
#if PIN_LCD_BL >= 0 && !defined(LCD_BL_PLAIN)
        {
            auto c = _light.config();
            c.pin_bl      = PIN_LCD_BL;
            c.invert      = false;
            c.freq        = 12000;
            c.pwm_channel = 7;
            _light.config(c);
            _panel.setLight(&_light);
        }
#endif

        // ---- 触摸 ----
#if HAS_TOUCH
#if defined(TOUCH_XPT2046)
        {
            auto c = _touch.config();
            c.x_min          = TP_X_MIN;
            c.x_max          = TP_X_MAX;
            c.y_min          = TP_Y_MIN;
            c.y_max          = TP_Y_MAX;
            c.pin_int        = PIN_TP_IRQ;
            c.pin_cs         = PIN_TP_CS;
            c.spi_host       = SPI2_HOST;   // 和屏共总线，靠 CS 区分
            c.freq           = TP_SPI_HZ;
            c.offset_rotation = 0;
            c.bus_shared     = true;
            _touch.config(c);
            _panel.setTouch(&_touch);
        }
#elif defined(TOUCH_CST816) || defined(TOUCH_GT911) || defined(TOUCH_FT5X06)
        {
            auto c = _touch.config();
#if defined(TOUCH_FT5X06)
  // ⚠ LovyanGFX 的 i2c_addr 收的是【7 位地址】，构造函数默认就是 0x38。
  //   千万别照 GT911 那样再 <<1 —— 左移成 0x70 后芯片完全不应答，
  //   _check_init() 永远 false，表现就是"屏正常但怎么点都没反应"。
  #ifdef TP_I2C_ADDR
            c.i2c_addr       = (TP_I2C_ADDR);
  #else
            c.i2c_addr       = 0x38;
  #endif
#else
            c.i2c_addr       = (0x15 << 1);
#endif
            c.pin_sda        = PIN_TP_SDA;
            c.pin_scl        = PIN_TP_SCL;
            c.pin_int        = PIN_TP_IRQ;
            c.pin_rst        = PIN_TP_RST;
            c.freq           = 400000;
            c.x_min          = 0;
            c.x_max          = LCD_W;
            c.y_min          = 0;
            c.y_max          = LCD_H;
#ifdef TP_OFFSET_ROT
            c.offset_rotation = TP_OFFSET_ROT;   // 触摸轴补偿，屏上翻/镜像就改这个
#else
            c.offset_rotation = 0;
#endif
            _touch.config(c);
            _panel.setTouch(&_touch);
        }
#endif   // 具体触摸型号
#endif   // HAS_TOUCH

        setPanel(&_panel);
    }

    // 运行时改触摸轴补偿，配合串口 tprot 命令现场试四个方向
    void setTouchRotation(uint8_t r) {
#if HAS_TOUCH
        auto c = _touch.config();      // config() 是值返回，必须读出来改完再写回
        c.offset_rotation = r & 3;
        _touch.config(c);
#endif
    }
};

static Lcd       s_lcd;
static bool      s_dispOk  = false;
static bool s_invertOn = (LCD_INVERT_COLOR != 0);   // 当前反色状态，运行时可切

// 触摸统计：给测试页显示"你点在哪个坐标"。
// 屏幕上直接看，不用串口、不用我这边跟着猜。
static uint16_t s_tpX = 0xFFFF, s_tpY = 0xFFFF;
static uint32_t s_tpCount = 0;
static bool     s_tpDown  = false;

static bool invert_load();
static bool      s_touchOk = false;
static uint8_t   s_bright  = 200;
static bool      s_uiPaused = false;
static bool      s_wireUp  = false;   // I2C 是否已 begin   // 测屏时暂停刷新

// LVGL 缓冲：只开一块，按脏矩形局部刷新
static lv_color_t s_buf[SCREEN_W * 24];
static lv_disp_draw_buf_t s_drawBuf;
static lv_disp_drv_t      s_dispDrv;
static lv_indev_drv_t     s_indevDrv;

// ============================================================
// 性能探针 —— 「卡」必须用数字定位，不能靠猜。
//   调用间隔：display_task 两次调用之间的实际间隔，理想 5ms。
//             这个数飙到几十 ms，说明主循环里有东西在堵。
//   handler ：lv_timer_handler 单次耗时（含刷屏）。
//   刷屏     ：一次 disp_flush 的耗时。
//   读触摸   ：一次 getTouch（I2C 事务）的耗时。
//   串口命令 perf 打印，perfreset 清零。
// ============================================================
static uint32_t s_pfTouchMax = 0, s_pfTouchSum = 0, s_pfTouchN = 0;
static uint32_t s_pfFlushMax = 0, s_pfFlushSum = 0, s_pfFlushN = 0;
static uint32_t s_pfTaskMax  = 0, s_pfTaskSum  = 0, s_pfTaskN  = 0;
static uint32_t s_pfGapMax   = 0, s_pfGapSum   = 0, s_pfGapN   = 0;
static uint32_t s_pfLastTaskUs = 0;
static uint32_t s_pfLastWarnMs = 0;
// 按住期间最长连续读空次数。这个数 >2 就说明驱动在乱报松手（INT 毛刺/总线干扰），
// 是"要点好几次才命中"的直接证据。
static uint16_t s_pfEmptyMax = 0;

static void disp_flush(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* px) {
    uint32_t t0 = micros();
    const uint32_t w = area->x2 - area->x1 + 1;
    const uint32_t h = area->y2 - area->y1 + 1;
    s_lcd.startWrite();
    s_lcd.setAddrWindow(area->x1, area->y1, w, h);
    s_lcd.writePixels(reinterpret_cast<lgfx::rgb565_t*>(px), w * h);
    s_lcd.endWrite();
    lv_disp_flush_ready(drv);

    uint32_t dt = micros() - t0;
    if (dt > s_pfFlushMax) s_pfFlushMax = dt;
    s_pfFlushSum += dt; ++s_pfFlushN;
}

// 触摸坐标实测原始范围（串口 tpminmax 看，tpcal auto 据此拉伸）。
static uint16_t s_tpMinX = 0xFFFF, s_tpMaxX = 0;
static uint16_t s_tpMinY = 0xFFFF, s_tpMaxY = 0;

// 触摸线性校准参数（存 NVS），默认 1:1 不拉伸
static int16_t s_calXMin = 0, s_calXMax = SCREEN_W - 1;
static int16_t s_calYMin = 0, s_calYMax = SCREEN_H - 1;
static bool    s_calActive = false;

static void touch_cal_load() {
    Preferences p;
    p.begin("cpb", true);
    if (p.isKey("tp_cal")) {
        int16_t v[4] = {0, SCREEN_W - 1, 0, SCREEN_H - 1};
        if (p.getBytes("tp_cal", v, sizeof(v)) == sizeof(v) &&
            v[1] > v[0] + 40 && v[3] > v[2] + 40) {
            s_calXMin = v[0]; s_calXMax = v[1];
            s_calYMin = v[2]; s_calYMax = v[3];
            s_calActive = true;
            Serial.printf("[TPCAL] 已加载 NVS 校准: x[%d..%d] y[%d..%d]\n",
                          s_calXMin, s_calXMax, s_calYMin, s_calYMax);
        }
    }
    p.end();
}

static inline uint16_t map_clamp(int32_t v, int32_t inMin, int32_t inMax, int32_t outMax) {
    if (inMax <= inMin) return (uint16_t)constrain(v, 0, outMax);
    int32_t m = (v - inMin) * outMax / (inMax - inMin);
    if (m < 0) m = 0;
    if (m > outMax) m = outMax;
    return (uint16_t)m;
}

static void touch_read(lv_indev_drv_t* drv, lv_indev_data_t* data) {
#if HAS_TOUCH
    // 松手消抖：FT6336 走 I2C 轮询，偶发一次读失败 / INT 电平抖一下，
    // 驱动就会返回 false。以前当作真松手直接报 RELEASED，LVGL 立刻取消
    // 这一下点击 —— 手感就是"按了没反应"。这里要求连续 2 次读空才算松手。
    static uint8_t  s_upCount = 0;
    static bool     s_pressed = false;
    static uint16_t s_anchorX = 0, s_anchorY = 0;   // 本次按下的落点锚
    static uint16_t s_holdX = SCREEN_W / 2, s_holdY = SCREEN_H / 2;
    static uint16_t s_emptyRun = 0;                 // 本次按住期间连续读空的次数

    uint16_t rawX = 0, rawY = 0;
    uint32_t t0  = micros();
    bool     got = s_lcd.getTouch(&rawX, &rawY);
    uint32_t dt  = micros() - t0;
    if (dt > s_pfTouchMax) s_pfTouchMax = dt;
    s_pfTouchSum += dt; ++s_pfTouchN;

    if (got) {
        if (s_emptyRun > s_pfEmptyMax) s_pfEmptyMax = s_emptyRun;
        s_emptyRun = 0;
        s_upCount  = 0;

        // 先记录原始坐标范围，供 tpminmax / tpcal auto 使用
        if (rawX < s_tpMinX) s_tpMinX = rawX;
        if (rawX > s_tpMaxX) s_tpMaxX = rawX;
        if (rawY < s_tpMinY) s_tpMinY = rawY;
        if (rawY > s_tpMaxY) s_tpMaxY = rawY;

        // 线性拉伸校准，消除边缘死区
        uint16_t x = s_calActive ? map_clamp(rawX, s_calXMin, s_calXMax, SCREEN_W - 1) : rawX;
        uint16_t y = s_calActive ? map_clamp(rawY, s_calYMin, s_calYMax, SCREEN_H - 1) : rawY;

        if (!s_pressed) {           // 新的一下，记下落点
            s_pressed = true;
            s_anchorX = x; s_anchorY = y;
        }

        // 按住期间小幅抖动一律钳到落点：
        // LVGL 判定点击是「按下命中的对象 == 松开命中的对象」。
        // 手指按住时抖 10~20px，松开那一刻坐标一漂出按钮，这一下就白点了。
        // 钳到落点后，松手坐标必然还在原按钮里 —— 这才是"点一次就中"的关键。
        // 真滑动（偏离 >16px）不钳，锚点跟着走，滚动手势照常。
        int dx = (int)x - (int)s_anchorX;
        int dy = (int)y - (int)s_anchorY;
        if (dx > -16 && dx < 16 && dy > -16 && dy < 16) {
            x = s_anchorX; y = s_anchorY;
        } else {
            s_anchorX = x; s_anchorY = y;
        }

        data->point.x = x;
        data->point.y = y;
        data->state   = LV_INDEV_STATE_PR;
        s_holdX = x; s_holdY = y;

        s_tpX = x; s_tpY = y;
        if (!s_tpDown) { s_tpDown = true; s_tpCount++; }   // 按下算一次，按住不重复计数

        // 这里【不】打串口：115200 下一行约 4~5ms，会实打实堵住触摸采样。
        // 要看坐标用串口命令 tpminmax / tpcal。
        return;
    }

    if (s_pressed) ++s_emptyRun;   // 只统计「按住期间」的读空，空闲时读空不算
    if (s_upCount < 2) {          // 还确认不了是松手，沿用上一次坐标、继续算按下
        ++s_upCount;
        data->point.x = s_holdX;
        data->point.y = s_holdY;
        data->state = LV_INDEV_STATE_PR;
        return;
    }
#endif
    data->state = LV_INDEV_STATE_REL;
    s_tpDown  = false;
    s_pressed = false;
}


bool display_init() {
    // ------------------------------------------------------------
    // I2C 那条 0x18：官方资料已确认它是 ES8311 音频解码芯片，不是 IO 扩展器。
    // 以前的固件往它写 0x03/0x01，纯属误伤（也是「屏上出现一条亮带」的真正原因
    // ——那是乱写音频 codec 寄存器搞出来的，跟屏没关系）。
    // 默认不动它；只有拿 PRESET_S3_28_DC18* 那几组老配置排查时才编进来。
    // ------------------------------------------------------------
#if defined(LCD_EXP_INIT)
    {
        Wire.begin(PIN_TP_SDA, PIN_TP_SCL, 400000);
        delay(50);
        Wire.beginTransmission(0x18);
        Wire.write((uint8_t)0x03); Wire.write((uint8_t)0x00);
        bool okCfg = (Wire.endTransmission() == 0);
        Wire.beginTransmission(0x18);
        Wire.write((uint8_t)0x01); Wire.write((uint8_t)0xFF);
        bool okOut = (Wire.endTransmission() == 0);
        Serial.printf("[EXP] 0x18 放开: 方向=%s 输出=%s\n",
                      okCfg ? "OK" : "失败", okOut ? "OK" : "失败");
        s_wireUp = true;
    }
#endif

    // ------------------------------------------------------------
    // ⚠ 顺序很重要（2026-11-24 用血换的）
    //   这块板的 LCD 复位脚和 ESP32 的 EN 是共用的，没有独立 RST。
    //   后果有两个：
    //     1) 烧录后 esptool 用 RTS 复位，屏和 MCU 同时放开复位，
    //        ILI9341 会把 boot 阶段 SPI 脚上的毛刺当成指令吃掉，
    //        内部状态机进未知态，init() 失败 → 必须拔插冷上电才恢复。
    //     2) 原来的代码是 init 失败就 return，背光根本没开，
    //        屏全黑，和"数据线全错"长得一模一样，排查时分不清。
    //   所以这里先把总线脚钉死、背光强行点亮，再 init，失败还重试。
    // ------------------------------------------------------------

    // 总线脚上电可能是浮空，先给确定电平，别让面板收垃圾
    pinMode(PIN_LCD_CS,   OUTPUT); digitalWrite(PIN_LCD_CS,   HIGH);  // 不选中
    pinMode(PIN_LCD_DC,   OUTPUT); digitalWrite(PIN_LCD_DC,   HIGH);
    pinMode(PIN_LCD_SCLK, OUTPUT); digitalWrite(PIN_LCD_SCLK, LOW);
    pinMode(PIN_LCD_MOSI, OUTPUT); digitalWrite(PIN_LCD_MOSI, LOW);
#if PIN_LCD_RST >= 0
    pinMode(PIN_LCD_RST,  OUTPUT); digitalWrite(PIN_LCD_RST,  HIGH);
#endif
    delay(80);

    // 背光先无条件点亮：init 失败也要能看到白屏/花屏，别死黑
#if PIN_LCD_BL >= 0
    pinMode(PIN_LCD_BL, OUTPUT);
    digitalWrite(PIN_LCD_BL, HIGH);
    delay(60);                  // 等背光升压稳住
#endif

    // init 失败重试：热复位后 ILI9341 状态不对是常态，别一次定生死
    for (int attempt = 1; attempt <= 3; attempt++) {
        s_dispOk = s_lcd.init();
        Serial.printf("[LCD] init() 第 %d 次: %s\n", attempt, s_dispOk ? "成功" : "失败");
        if (s_dispOk) break;
        s_lcd.writeCommand(0x01);   // SWRESET 软复位兜底
        delay(250);
    }
    if (!s_dispOk) {
        Serial.println("[LCD] 三次 init 都失败。多半是热复位没让屏真正断电 ——");
        Serial.println("[LCD] 拔掉 USB 再插一次（冷上电），不要只按 RESET。");
        return false;
    }

    s_lcd.setRotation(LCD_ROTATION);

    // 反色：优先用 NVS 里记下的那个值（用户在测试页现场试出来的），
    // 没有记录才用 board_profile.h 的默认值。
    s_invertOn = invert_load();
    s_lcd.invertDisplay(s_invertOn);

    // 先在屏上刷一块纯色，证明数据通路真的通了（不等 LVGL 起来）。
    // 启动瞬间能看到这一下，就说明"屏 + 总线 + 驱动"三样都对。
    s_lcd.fillScreen(0x0841);   // 深蓝灰，刷黑看不出区别
    delay(120);

#ifndef LCD_BL_PLAIN
    // 背光刚才已用 digitalWrite 点亮，这里交给 PWM 通道正式接管（支持调光）
    s_lcd.setBrightness(s_bright);
#else
    Serial.printf("[LCD] 背光 GPIO%d 直流常高（LCD_BL_PLAIN）\n", PIN_LCD_BL);
#endif

#if HAS_TOUCH
    touch_cal_load();
    {
        uint16_t tx = 0, ty = 0;
        (void)s_lcd.getTouch(&tx, &ty);
    }
    s_touchOk = true;
#else
    s_touchOk = false;
#endif

    Serial.printf("[LCD] %dx%d 屏就绪, 触摸: %s\n",
                  (int)s_lcd.width(), (int)s_lcd.height(),
                  s_touchOk ? TOUCH_KIND : "无");
    return true;
}

void display_lvgl_init() {
    lv_init();

    lv_disp_draw_buf_init(&s_drawBuf, s_buf, nullptr, SCREEN_W * 24);

    lv_disp_drv_init(&s_dispDrv);
    s_dispDrv.hor_res  = s_lcd.width();
    s_dispDrv.ver_res  = s_lcd.height();
    s_dispDrv.flush_cb = disp_flush;
    s_dispDrv.draw_buf = &s_drawBuf;
    lv_disp_drv_register(&s_dispDrv);

    lv_indev_drv_init(&s_indevDrv);
    s_indevDrv.type      = LV_INDEV_TYPE_POINTER;
    s_indevDrv.read_cb   = touch_read;
    // 手指按下后，坐标移动超过 scroll_limit 像素，LVGL 就当成「你在滚动」，
    // 直接把这一下 CLICKED 取消掉。
    //   原来写 6 —— 比 LVGL 默认的 10 还严。FT6336 自身抖动就有 ±3px，
    //   手指按下去的自然位移 5~15px，所以经常一点就变成滚动，手感极差。
    // 这里放到 24：正常点击几乎不可能被判成滚动，真滑动照样能滚。
    s_indevDrv.scroll_limit   = 24;
    s_indevDrv.gesture_limit  = 60;   // 手势要移动更多才算（默认 50）
    s_indevDrv.long_press_time = 450; // 长按判定 450ms
    lv_indev_drv_register(&s_indevDrv);
}

void display_task() {
    if (s_uiPaused) return;

    // 记两次调用之间的真实间隔。理想 5ms（loop 里的 delay(5)）。
    // 一旦飙到几十 ms，就说明 loop 被别的东西堵住了（串口打印、联网、刷屏）。
    uint32_t nowUs = micros();
    if (s_pfLastTaskUs) {
        uint32_t gap = nowUs - s_pfLastTaskUs;
        if (gap > s_pfGapMax) s_pfGapMax = gap;
        s_pfGapSum += gap; ++s_pfGapN;
        // 超过 25ms 就当场记一笔，不用等 perf 命令 —— 卡的那一下直接抓现行
        // （40ms 抓不到那种"不算卡但手感钝"的情况）
        uint32_t ms = millis();
        if (gap > 25000 && ms - s_pfLastWarnMs > 800) {
            s_pfLastWarnMs = ms;
            Serial.printf("[PERF] 界面被堵 %lu ms（上一次刷新后隔了这么久）\n",
                          (unsigned long)(gap / 1000));
        }
    }
    s_pfLastTaskUs = nowUs;

    uint32_t t0 = micros();
    lv_timer_handler();
    uint32_t dt = micros() - t0;
    if (dt > s_pfTaskMax) s_pfTaskMax = dt;
    s_pfTaskSum += dt; ++s_pfTaskN;
}

void display_setBrightness(uint8_t v) {
    s_bright = v;
#if defined(LCD_BL_PLAIN)
    pinMode(PIN_LCD_BL, OUTPUT);
    digitalWrite(PIN_LCD_BL, v > 0 ? HIGH : LOW);
#elif PIN_LCD_BL >= 0
    s_lcd.setBrightness(v);
#endif
}

uint8_t display_getBrightness() { return s_bright; }

void display_sleep(bool sleep) {
#if defined(LCD_BL_PLAIN)
    pinMode(PIN_LCD_BL, OUTPUT);
    digitalWrite(PIN_LCD_BL, sleep ? LOW : HIGH);
#elif PIN_LCD_BL >= 0
    s_lcd.setBrightness(sleep ? 0 : s_bright);
#endif
}

bool display_ok() { return s_dispOk; }
bool touch_ok()   { return s_touchOk; }

// ============================================================
// 引脚排查工具
// 屏黑的时候只有两种可能：背光没开（整块死黑）或数据线不对（有微光无画面）。
// 这两个函数就是用来把两种情况分开的。
// ============================================================
void display_bl_pin(int pin, bool on) {
    if (pin < 0) return;
    pinMode(pin, OUTPUT);
    digitalWrite(pin, on ? HIGH : LOW);
}

void display_bl_sweep(int from, int to) {
    // S3 上能当背光的脚：排掉 19/20（USB）、43/44（串口）、26~37（Flash/PSRAM）
    // 也排掉屏自己的总线脚（9/10/11/12/13/46），免得把白画面打乱
    static const int pins[] = {
        45, 47, 48, 1, 2, 3, 4, 5, 6, 7, 8,
        14, 15, 16, 17, 18, 21, 38, 39, 40, 41, 42,
        43, 44                       // 串口脚：改用 USB 后可能被挪来做背光
    };
    const int n = sizeof(pins) / sizeof(pins[0]);
    if (to <= 0 || to > n) to = n;
    if (from < 0) from = 0;

    // 保持白画面：LVGL 停掉，然后刷白，扫描期间不再重绘
    s_uiPaused = true;
    display_fill(255, 255, 255);
    delay(200);

    Serial.printf("\n===== 背光扫描 [%d..%d] / 共 %d 个 =====", from, to - 1, n);
    Serial.println("（画面应保持全白，哪一下变亮就是那个脚）");

    for (int i = from; i < to; i++) {
        int p = pins[i];
        Serial.printf("[%02d] GPIO%-2d 高 ... ", i, p); Serial.flush();
        ledcDetachPin(p);
        pinMode(p, OUTPUT);
        digitalWrite(p, HIGH);
        delay(1200);
        digitalWrite(p, LOW);
        pinMode(p, INPUT);          // 松手，避免一直占着
        Serial.println("低");
    }
    Serial.printf("===== 本轮结束（%d..%d）=====\n", from, to - 1);
}

void display_fill(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    s_lcd.fillScreen(c);
    Serial.printf("[LCD] 全屏填充 R=%u G=%u B=%u\n", r, g, b);
}

// Wire 必须先 begin 才能收发。之前 i2c_dump / i2c_write 漏了这一步，
// 只有先跑过 i2cscan 的会话才能读出数据，单独调用全是 NAK（等于白测）。
static void wire_ensure() {
    if (s_wireUp) return;
    Wire.begin(PIN_TP_SDA, PIN_TP_SCL, 400000);
    delay(60);
    s_wireUp = true;
}

void i2c_scan(int sda, int scl) {
    Wire.begin(sda, scl, 400000);
    delay(60);
    s_wireUp = true;
    Serial.printf("[I2C] 扫描 SDA=%d SCL=%d ...\n", sda, scl);
    int found = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) {
            Serial.printf("[I2C]   0x%02X 在线\n", a);
            found++;
        }
    }
    Serial.printf("[I2C] 共 %d 个设备\n", found);
}

void i2c_dump(int addr, int start) {
    wire_ensure();
    if (start < 0) start = 0;
    if (start > 0xF0) start = 0xF0;
    Serial.printf("[I2C] 读 0x%02X 的寄存器 0x%02X~0x%02X：\n", addr, start, start + 15);
    for (int i = 0; i < 16; i++) {
        int r = start + i;
        Wire.beginTransmission(addr);
        Wire.write((uint8_t)r);
        if (Wire.endTransmission(false) != 0) {
            Serial.printf("  reg 0x%02X : NAK（读不了）\n", r);
            continue;
        }
        int n = Wire.requestFrom((uint8_t)addr, (uint8_t)1);
        if (n == 1) {
            uint8_t v = Wire.read();
            Serial.printf("  reg 0x%02X = 0x%02X  (%d)\n", r, v, v);
        } else {
            Serial.printf("  reg 0x%02X : 无数据\n", r);
        }
    }
    // FT6x36 专用解读：0xA3=CIPHER, 0xA8=VENDID，跟 LovyanGFX 的判定条件对齐
    if (addr == 0x38 && start == 0xA3) {
        Serial.println("[TP] 0xA3=CIPHER 0xA8=VENDID；LovyanGFX 要求 0xA8 非 0 才认这块触摸");
    }
}

void i2c_write(int addr, int reg, int val) {
    wire_ensure();
    Wire.beginTransmission(addr);
    Wire.write((uint8_t)reg);
    Wire.write((uint8_t)val);
    int e = Wire.endTransmission();
    Serial.printf("[I2C] 写 0x%02X[0x%02X]=0x%02X  结果=%d(%s)\n",
                  addr, reg, val, e, e == 0 ? "OK" : "失败");
}
void display_color_cycle() {
    Serial.println("[LCD] 六色循环，每色 1 秒：红 绿 蓝 白 红 绿");
    const uint8_t seq[6][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 0, 255},
        {255, 255, 255}, {255, 0, 0}, {0, 255, 0}
    };
    for (int i = 0; i < 6; i++) {
        display_fill(seq[i][0], seq[i][1], seq[i][2]);
        delay(1000);
    }
    Serial.println("[LCD] 循环结束");
}

// ---- 暂停刷新：测屏时必须停 LVGL，否则界面马上把测试颜色盖掉 ----
void display_pause(bool paused) {
    s_uiPaused = paused;
    Serial.printf("[LCD] LVGL 刷新%s\n", paused ? "已暂停" : "已恢复");
}
bool display_is_paused() { return s_uiPaused; }

void lcd_bl_test(int pin) {
    s_uiPaused = true;          // 先把界面停掉

    if (pin >= 0) {
        // LGFX 的 PWM 背光占着 LEDC 通道，必须解绑，否则 digitalWrite 无效
        ledcDetachPin(pin);
        pinMode(pin, OUTPUT);
        digitalWrite(pin, HIGH);
        Serial.printf("[BLTEST] GPIO%d 拉高\n", pin);
    } else {
        Serial.println("[BLTEST] 不驱动任何脚");
    }

    const uint8_t seq[4][3] = {
        {255, 255, 255}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}
    };
    const char* nm[4] = {"白", "红", "绿", "蓝"};
    for (int i = 0; i < 4; i++) {
        display_fill(seq[i][0], seq[i][1], seq[i][2]);
        Serial.printf("[BLTEST] 正在显示：%s\n", nm[i]);
        delay(1200);
    }
    Serial.println("[BLTEST] 结束（界面仍是暂停的，发 uiresume 恢复）");
}

// ============================================================
// 触摸两级验证
//   tp_raw  ：绕过 LovyanGFX，直接读芯片 0x02(点数) / 0x03~0x06(坐标)
//             用来判断「芯片有没有检测到手指」，与驱动无关。
//   tp_live ：走完整驱动链路，用来判断「驱动有没有把事件交给 LVGL」。
// 两者一起看就能定位问题在哪一层：
//   raw 有、live 没有  → 驱动/映射问题
//   raw 也没有          → 面板或 FPC 没接好（硬件层）
// ============================================================
void tp_raw_test(int seconds) {
#if HAS_TOUCH
    if (seconds <= 0) seconds = 15;
    wire_ensure();
#if defined(PIN_TP_IRQ) && PIN_TP_IRQ >= 0
    pinMode(PIN_TP_IRQ, INPUT_PULLUP);
#endif
    Serial.printf("\n[TPRAW] %d 秒内请按住屏幕不放（松开也算一次变化）\n", seconds);
    uint32_t t0 = millis();
    int lastPts = -1, lastInt = -1;
    while (millis() - t0 < (uint32_t)seconds * 1000) {
        uint8_t pts = 0;
        Wire.beginTransmission(0x38);
        Wire.write((uint8_t)0x02);
        if (Wire.endTransmission(false) == 0 &&
            Wire.requestFrom((uint8_t)0x38, (uint8_t)1) == 1) {
            pts = Wire.read() & 0x0F;
        }
#if defined(PIN_TP_IRQ) && PIN_TP_IRQ >= 0
        int intLv = digitalRead(PIN_TP_IRQ);
#else
        int intLv = -1;
#endif
        if ((int)pts != lastPts || intLv != lastInt) {
            Serial.printf("[TPRAW] 点数=%u  INT=%d\n", pts, intLv);
            lastPts = pts; lastInt = intLv;
        }
        if (pts > 0) {
            Wire.beginTransmission(0x38);
            Wire.write((uint8_t)0x03);
            if (Wire.endTransmission(false) == 0 &&
                Wire.requestFrom((uint8_t)0x38, (uint8_t)4) == 4) {
                uint8_t b[4];
                for (int i = 0; i < 4; i++) b[i] = Wire.read();
                uint16_t x = (uint16_t)(((b[0] & 0x0F) << 8) | b[1]);
                uint16_t y = (uint16_t)(((b[2] & 0x0F) << 8) | b[3]);
                Serial.printf("[TPRAW]   x=%u y=%u  (点位 %u)\n", x, y, pts);
            }
        }
        delay(100);
    }
    Serial.println("[TPRAW] 结束");
#else
    Serial.println("[TPRAW] 当前配置没有触摸，忽略");
#endif
}

void tp_live_test(int seconds) {
#if HAS_TOUCH
    if (seconds <= 0) seconds = 15;
    Serial.printf("\n[TPLV] %d 秒内请点/按屏幕，这里走完整驱动链路\n", seconds);
    uint32_t t0 = millis();
    int hits = 0;
    while (millis() - t0 < (uint32_t)seconds * 1000) {
        uint16_t x = 0, y = 0;
        if (s_lcd.getTouch(&x, &y)) {
            hits++;
            Serial.printf("[TPLV] x=%u y=%u\n", x, y);
        }
        delay(70);
    }
    Serial.printf("[TPLV] 结束，共 %d 次有效触摸\n", hits);
#else
    Serial.println("[TPLV] 当前配置没有触摸，忽略");
#endif
}

// 运行时切换触摸轴补偿：0~3 分别对应四种方向组合。
// 让用户现场试，不用为了一个数字反复烧录。
void touch_set_rotation(int r) {
    r &= 3;
    s_lcd.setTouchRotation((uint8_t)r);
    uint8_t eff = (uint8_t)((LCD_ROTATION + r) & 3);
    Serial.printf("[TPROT] 触摸offset=%d  等效r=%d  (", r, eff);
    if (eff & 1) Serial.print("交换XY ");
    if (eff & 2) Serial.print("X翻转 ");
    bool vf = (1 << eff) & 0b10010110;
    if (vf) Serial.print("Y翻转 ");
    Serial.println(")");
    Serial.println("[TPROT] 请点左上角确认是否落在左上角");
}

// ============================================================
// 颜色校验页（一屏看完）
//   上 2/3：八个纯色块，每块写自己的英文名
//           RED 显示成蓝 → 红蓝互换(RGB/BGR)；全变底片 → 反色
//   下 1/3：32 级灰阶，判断是不是只有黑白没有过渡
// 用 LGFX 直接画、并暂停 LVGL，这样画面不会被界面盖回去
// ============================================================
void color_test_page() {
    s_uiPaused = true;
    delay(30);
    auto& g = s_lcd;
    const int W = g.width();
    const int H = g.height();

    struct Swatch { uint16_t c; const char* n; bool darkText; };
    const Swatch tbl[8] = {
        {0xF800, "RED",     false},
        {0x07E0, "GREEN",   false},
        {0x001F, "BLUE",    false},
        {0xFFFF, "WHITE",   true },
        {0x07FF, "CYAN",    true },
        {0xF81F, "MAGENTA", true },
        {0xFFE0, "YELLOW",  true },
        {0x0000, "BLACK",   false},
    };

    const int gh   = 34;              // 灰阶条高度
    const int areaH = H - gh;
    const int cw   = W / 4;
    const int ch   = areaH / 2;

    g.startWrite();
    for (int i = 0; i < 8; i++) {
        int x = (i % 4) * cw;
        int y = (i / 4) * ch;
        int w = (i % 4 == 3) ? (W - x) : cw;   // 最右列补齐，避免留缝
        int h = (i / 4 == 1) ? (areaH - y) : ch;
        g.fillRect(x, y, w, h, tbl[i].c);
        g.setTextDatum(middle_center);
        g.setTextSize(2);
        g.setTextColor(tbl[i].darkText ? 0x0000 : 0xFFFF, tbl[i].c);
        g.drawString(tbl[i].n, x + w / 2, y + h / 2);
    }
    // 32 级灰阶
    for (int i = 0; i < 32; i++) {
        uint8_t v = (uint8_t)(i * 255 / 31);
        uint16_t c = (uint16_t)(((v & 0xF8) << 8) | ((v & 0xFC) << 3) | (v >> 3));
        int x = i * W / 32;
        int w = (i == 31) ? (W - x) : (W / 32 + 1);
        g.fillRect(x, H - gh, w, gh, c);
    }
    g.endWrite();

    Serial.println("[COLOR] 色块页已显示：");
    Serial.println("  上排 RED GREEN BLUE WHITE / 下排 CYAN MAGENTA YELLOW BLACK");
    Serial.println("  底部 32 级灰阶。看完发 uiresume 恢复界面");
}

// ============================================================
// 反色开关（运行时可切）
//   ILI9341 的 INVON/INVOFF 直接反相整个面板。
//   颜色看着像底片、红变青、白变黑 → 切一下就知道对不对。
// ============================================================
// 反色状态存 NVS：点按钮调到对的那个，以后每次启动都按它来，
// 重新烧固件也不会丢（除非整片擦除）。
static void invert_save(bool on) {
    Preferences p;
    p.begin("cpb", false);
    p.putBool("inv", on);
    p.end();
}

static bool invert_load() {
    Preferences p;
    p.begin("cpb", true);
    bool has = p.isKey("inv");
    bool v = has ? p.getBool("inv") : (LCD_INVERT_COLOR != 0);
    p.end();
    Serial.printf("[LCD] 反色设定: %s%s\n", v ? "开" : "关", has ? "（NVS已存）" : "（默认值）");
    return v;
}

void display_set_invert(bool on) {
    s_invertOn = on;
    s_lcd.invertDisplay(on);
    invert_save(on);
    Serial.printf("[LCD] 反色 = %s（已记住）\n", on ? "开" : "关");
}

bool display_get_invert() { return s_invertOn; }

void display_toggle_invert() { display_set_invert(!s_invertOn); }

// 取触摸统计（测试页显示用）
void display_touch_stat(uint16_t* x, uint16_t* y, uint32_t* n) {
    if (x) *x = s_tpX;
    if (y) *y = s_tpY;
    if (n) *n = s_tpCount;
}

void display_touch_stat_reset() {
    s_tpX = 0xFFFF; s_tpY = 0xFFFF; s_tpCount = 0;
}

void display_touch_range_report() {
    Serial.printf("[TPRANGE] x: %u ~ %u   y: %u ~ %u   (屏 %dx%d)\n",
                  (unsigned)s_tpMinX, (unsigned)s_tpMaxX,
                  (unsigned)s_tpMinY, (unsigned)s_tpMaxY,
                  SCREEN_W, SCREEN_H);
    if (s_tpMaxX == 0 && s_tpMaxY == 0) {
        Serial.println("[TPRANGE] 还没有任何触摸记录，先在屏上贴着四边各划一下");
        return;
    }
    // 屏宽 320 / 高 240，触摸最大值明显小于它就说明边上有死区
    if (s_tpMaxX + 6 < SCREEN_W)
        Serial.printf("[TPRANGE] 右边缺 %d px（触摸只到 %u）\n",
                      SCREEN_W - s_tpMaxX, (unsigned)s_tpMaxX);
    if (s_tpMinX > 6)
        Serial.printf("[TPRANGE] 左边缺 %d px\n", (unsigned)s_tpMinX);
    if (s_tpMaxY + 6 < SCREEN_H)
        Serial.printf("[TPRANGE] 下边缺 %d px（触摸只到 %u）\n",
                      SCREEN_H - s_tpMaxY, (unsigned)s_tpMaxY);
    if (s_tpMinY > 6)
        Serial.printf("[TPRANGE] 上边缺 %d px\n", (unsigned)s_tpMinY);
}

void display_touch_range_reset() {
    s_tpMinX = 0xFFFF; s_tpMaxX = 0;
    s_tpMinY = 0xFFFF; s_tpMaxY = 0;
    Serial.println("[TPRANGE] 已清零，贴着四边划一遍再看 tpminmax 或发 tpcal auto");
}

void display_touch_cal_report() {
    Serial.printf("[TPCAL] 状态=%s  映射 x[%d..%d]->0..%d  y[%d..%d]->0..%d\n",
                  s_calActive ? "已启用" : "默认1:1",
                  s_calXMin, s_calXMax, SCREEN_W - 1,
                  s_calYMin, s_calYMax, SCREEN_H - 1);
    display_touch_range_report();
}

void display_touch_cal_set(int xMin, int xMax, int yMin, int yMax) {
    if (xMax <= xMin + 40 || yMax <= yMin + 40) {
        Serial.println("[TPCAL] 参数无效（范围太小），用法: tpcal <xmin> <xmax> <ymin> <ymax>");
        return;
    }
    s_calXMin = (int16_t)xMin;
    s_calXMax = (int16_t)xMax;
    s_calYMin = (int16_t)yMin;
    s_calYMax = (int16_t)yMax;
    s_calActive = true;

    int16_t v[4] = {s_calXMin, s_calXMax, s_calYMin, s_calYMax};
    Preferences p;
    p.begin("cpb", false);
    p.putBytes("tp_cal", v, sizeof(v));
    p.end();
    Serial.printf("[TPCAL] 已保存校准: x[%d..%d] y[%d..%d]（立即生效）\n",
                  s_calXMin, s_calXMax, s_calYMin, s_calYMax);
}

bool display_touch_cal_auto() {
    if (s_tpMinX == 0xFFFF || s_tpMaxX <= s_tpMinX + 40 ||
        s_tpMinY == 0xFFFF || s_tpMaxY <= s_tpMinY + 40) {
        Serial.println("[TPCAL] 采样范围不足：先用手指贴着屏幕四条边各划一遍，再发 tpcal auto");
        return false;
    }
    display_touch_cal_set(s_tpMinX, s_tpMaxX, s_tpMinY, s_tpMaxY);
    return true;
}

void display_touch_cal_reset() {
    s_calXMin = 0; s_calXMax = SCREEN_W - 1;
    s_calYMin = 0; s_calYMax = SCREEN_H - 1;
    s_calActive = false;
    Preferences p;
    p.begin("cpb", false);
    p.remove("tp_cal");
    p.end();
    Serial.println("[TPCAL] 已恢复默认 1:1 映射");
}

// ------------------------------------------------------------
// 性能报告
// ------------------------------------------------------------
static void pfLine(const char* name, uint32_t sum, uint32_t n, uint32_t mx) {
    if (n == 0) { Serial.printf("[PERF] %-8s 无数据\n", name); return; }
    Serial.printf("[PERF] %-8s 平均 %6.1f ms   最大 %6.1f ms   n=%lu\n",
                  name, (double)sum / n / 1000.0, (double)mx / 1000.0,
                  (unsigned long)n);
}

void display_perf_report() {
    pfLine("调用间隔", s_pfGapSum,   s_pfGapN,   s_pfGapMax);   // 想 ~5ms
    pfLine("handler",  s_pfTaskSum,  s_pfTaskN,  s_pfTaskMax);
    pfLine("刷屏",     s_pfFlushSum, s_pfFlushN, s_pfFlushMax);
    pfLine("读触摸",   s_pfTouchSum, s_pfTouchN, s_pfTouchMax);
    Serial.printf("[PERF] 按住期间最长连续读空 %u 次（>2 = 驱动在乱报松手）\n",
                  (unsigned)s_pfEmptyMax);
    Serial.println("[PERF] 判读：调用间隔 >>5ms = 主循环被堵；");
    Serial.println("[PERF]       handler 常年 >20ms = 界面重绘太重；");
    Serial.println("[PERF]       读触摸 >3ms = I2C 慢，会拖累采样。");
}

void display_perf_reset() {
    s_pfTouchMax = s_pfTouchSum = s_pfTouchN = 0;
    s_pfFlushMax = s_pfFlushSum = s_pfFlushN = 0;
    s_pfTaskMax  = s_pfTaskSum  = s_pfTaskN  = 0;
    s_pfGapMax   = s_pfGapSum   = s_pfGapN   = 0;
    s_pfEmptyMax = 0;
    s_pfLastTaskUs = 0;
    Serial.println("[PERF] 已清零，去点几下屏幕再看 perf");
}
