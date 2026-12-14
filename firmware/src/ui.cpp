#include "ui.h"
#include "app_state.h"
#include "board_profile.h"
#include "display_port.h"
#include "job_storage.h"

#include <Arduino.h>
#include <lvgl.h>

LV_FONT_DECLARE(font_zh_16);

// ============================================================
// v3.0 极简绘本卡通风配色（严格 60-30-10）
// ============================================================
#define C_BG        0xF7F5F0   // 60% 柔和奶油白
#define C_CARD      0xFFFFFF   // 纯白卡片
#define C_CARD_SEL  0xEAF2FF   // 浅雾蓝选中底
#define C_BORDER    0xDDE3EC   // 细腻冷灰描边
#define C_INK       0x2D3142   // 30% 温润深炭灰
#define C_DIM       0x8C93A4   // 次要灰字
#define C_BLUE      0x4A89F3   // 10% 唯一晴空蓝主色
#define C_TRACK     0xE6ECF5   // 进度轨底色
#define C_GREEN     0x34C759   // 极少点缀：在线绿点
#define C_RED       0xE55353   // 极少点缀：删/重启/离线
#define C_BLUSH     0xFFB3B3   // 吉祥物小腮红

#define F_ZH   (&font_zh_16)
#define F_N20  (&lv_font_montserrat_20)
#define F_N28  (&lv_font_montserrat_28)

// ============================================================
// 屏幕与控件句柄
// ============================================================
static lv_obj_t* s_scrMain  = nullptr;
static lv_obj_t* s_scrWifi  = nullptr;
static lv_obj_t* s_scrColor = nullptr;

// 顶栏
static lv_obj_t* s_topWifiDot = nullptr;
static lv_obj_t* s_topIp      = nullptr;
static lv_obj_t* s_topBlePill = nullptr;
static lv_obj_t* s_topBleTxt  = nullptr;
static lv_obj_t* s_topClock   = nullptr;

// 4 Tab + 底部 Dock
static lv_obj_t* s_tabs[4]     = {nullptr};
static lv_obj_t* s_navPills[4] = {nullptr};
static lv_obj_t* s_navIcons[4] = {nullptr};
static lv_obj_t* s_navLbls[4]  = {nullptr};
static int       s_curTab      = 0;

// Tab 0: 首页（萌宠仪表盘）
static lv_obj_t* s_hmArc       = nullptr;
static lv_obj_t* s_hmArcLbl    = nullptr;
static lv_obj_t* s_eyeL        = nullptr;
static lv_obj_t* s_eyeR        = nullptr;
static lv_obj_t* s_paperOut    = nullptr;
static lv_obj_t* s_hmModeTitle = nullptr;
static lv_obj_t* s_hmModeDot   = nullptr;
static lv_obj_t* s_hmModeSub   = nullptr;
static lv_obj_t* s_hmTotal     = nullptr;
static lv_obj_t* s_hmLocal     = nullptr;
static bool      s_mascotBusy  = false;

// Tab 1: 输出模式
static lv_obj_t* s_outCards[3]  = {nullptr};
static lv_obj_t* s_outChecks[3] = {nullptr};
static lv_obj_t* s_outSub[3]    = {nullptr};
static lv_obj_t* s_outLocBar    = nullptr;
static lv_obj_t* s_swFallback   = nullptr;

// Tab 2: 队列
static lv_obj_t* s_qSummary = nullptr;
static lv_obj_t* s_qList    = nullptr;
static StoredJob s_qItems[STORAGE_LIST_MAX];
static int       s_qItemCnt = 0;

// Tab 3: 设置
static lv_obj_t* s_setWifiSub   = nullptr;
static lv_obj_t* s_setDevLbl    = nullptr;
static lv_obj_t* s_setVoiceSw   = nullptr;
static lv_obj_t* s_setVolLbl    = nullptr;
static lv_obj_t* s_setBrightLbl = nullptr;

// 通用二次确认弹窗（防误触重启/清空）
static lv_obj_t* s_cfmMask = nullptr;
static lv_obj_t* s_cfmMsg  = nullptr;
static int       s_cfmAct  = 0;   // 1=重启, 2=清空队列

// WiFi 配网独立页
static lv_obj_t* s_wifiSpin    = nullptr;
static lv_obj_t* s_wifiMsgLbl  = nullptr;
static lv_obj_t* s_wifiList    = nullptr;
static lv_obj_t* s_wifiPwdMask = nullptr;
static lv_obj_t* s_wifiPwdSsid = nullptr;
static lv_obj_t* s_wifiTa      = nullptr;
static lv_obj_t* s_wifiKb      = nullptr;
static WifiApInfo s_scanList[WIFI_SCAN_MAX];
static int        s_scanListCnt = 0;
static char       s_pickSsid[33] = {0};

// 屏幕测试页
static lv_obj_t* s_colName  = nullptr;
static lv_obj_t* s_colSub   = nullptr;
static lv_obj_t* s_colTip   = nullptr;
static lv_obj_t* s_colBack  = nullptr;
static lv_obj_t* s_colInv   = nullptr;
static lv_obj_t* s_colTP    = nullptr;
static lv_obj_t* s_colGray  = nullptr;
static int       s_colIdx   = 0;

// ============================================================
// 基础组件工厂（奶油白 + 轻阴影 + 按下微弹手感）
// ============================================================
static lv_obj_t* mkBox(lv_obj_t* parent, uint32_t bg, int radius, int pad = 6) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_pad_all(o, pad, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t* mkCard(lv_obj_t* parent, int radius = 12, int pad = 8) {
    lv_obj_t* o = mkBox(parent, C_CARD, radius, pad);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_shadow_width(o, 8, 0);
    lv_obj_set_style_shadow_ofs_y(o, 2, 0);
    lv_obj_set_style_shadow_opa(o, LV_OPA_10, 0);
    lv_obj_set_style_shadow_color(o, lv_color_hex(C_INK), 0);
    return o;
}

static lv_obj_t* mkLabel(lv_obj_t* parent, const lv_font_t* f, uint32_t col, const char* txt = "") {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t* mkPillBtn(lv_obj_t* parent, const char* txt, uint32_t bg, uint32_t fg, uint32_t border) {
    lv_obj_t* b = lv_btn_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_set_style_translate_y(b, 1, LV_STATE_PRESSED);   // 按下 Q 弹下沉
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(border), 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_ext_click_area(b, 6);
    lv_obj_t* l = mkLabel(b, F_ZH, fg, txt);
    lv_obj_center(l);
    return b;
}

// ============================================================
// 萌宠小打印机吉祥物（纯 LVGL 矢量拼绘 + 眨眼 & 吐纸动效）
// ============================================================
static void buildMascot(lv_obj_t* parent) {
    lv_obj_t* box = mkBox(parent, 0, 0, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_size(box, 64, 62);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, -4);

    // 顶部进纸
    lv_obj_t* topPaper = mkBox(box, C_CARD, 3, 0);
    lv_obj_set_size(topPaper, 28, 12);
    lv_obj_set_style_border_width(topPaper, 2, 0);
    lv_obj_set_style_border_color(topPaper, lv_color_hex(C_INK), 0);
    lv_obj_align(topPaper, LV_ALIGN_TOP_MID, 0, 2);

    // 主机身
    lv_obj_t* body = mkBox(box, C_CARD, 10, 0);
    lv_obj_set_size(body, 52, 34);
    lv_obj_set_style_border_width(body, 2, 0);
    lv_obj_set_style_border_color(body, lv_color_hex(C_INK), 0);
    lv_obj_align(body, LV_ALIGN_TOP_MID, 0, 11);

    // 眼睛
    s_eyeL = mkBox(body, C_INK, 3, 0);
    lv_obj_set_size(s_eyeL, 5, 5);
    lv_obj_set_pos(s_eyeL, 12, 9);

    s_eyeR = mkBox(body, C_INK, 3, 0);
    lv_obj_set_size(s_eyeR, 5, 5);
    lv_obj_set_pos(s_eyeR, 31, 9);

    // 微笑小嘴
    lv_obj_t* mouth = mkBox(body, C_INK, 2, 0);
    lv_obj_set_size(mouth, 8, 2);
    lv_obj_set_pos(mouth, 20, 15);

    // 淡粉小腮红
    lv_obj_t* bL = mkBox(body, C_BLUSH, 3, 0);
    lv_obj_set_size(bL, 7, 4);
    lv_obj_set_pos(bL, 7, 15);
    lv_obj_t* bR = mkBox(body, C_BLUSH, 3, 0);
    lv_obj_set_size(bR, 7, 4);
    lv_obj_set_pos(bR, 34, 15);

    // 出纸槽黑线
    lv_obj_t* slot = mkBox(body, C_INK, 1, 0);
    lv_obj_set_size(slot, 30, 3);
    lv_obj_align(slot, LV_ALIGN_BOTTOM_MID, 0, -4);

    // 吐出的小面单纸条（带上下弹动动画）
    s_paperOut = mkBox(box, C_CARD, 2, 0);
    lv_obj_set_size(s_paperOut, 24, 16);
    lv_obj_set_style_border_width(s_paperOut, 2, 0);
    lv_obj_set_style_border_color(s_paperOut, lv_color_hex(C_INK), 0);
    lv_obj_align(s_paperOut, LV_ALIGN_BOTTOM_MID, 0, -2);

    lv_obj_t* ln1 = mkBox(s_paperOut, C_DIM, 1, 0);
    lv_obj_set_size(ln1, 14, 2); lv_obj_set_pos(ln1, 3, 4);
    lv_obj_t* ln2 = mkBox(s_paperOut, C_BLUE, 1, 0);
    lv_obj_set_size(ln2, 10, 2); lv_obj_set_pos(ln2, 3, 8);
}

// 眨眼 + 吐纸定时器（柔和不占 CPU）
static void mascot_anim_timer(lv_timer_t* t) {
    (void)t;
    if (lv_scr_act() != s_scrMain || s_curTab != 0) return;
    static uint8_t tick = 0;
    tick++;

    // 每 ~3.2s 眨一次眼
    if (s_eyeL && s_eyeR) {
        bool blink = (tick % 16 == 0);
        lv_obj_set_height(s_eyeL, blink ? 1 : 5);
        lv_obj_set_height(s_eyeR, blink ? 1 : 5);
    }
    // 接收/推送/暂存时，小纸条上下轻轻吐纸
    if (s_paperOut) {
        int dy = s_mascotBusy ? ((tick % 2 == 0) ? 0 : -4) : -2;
        lv_obj_align(s_paperOut, LV_ALIGN_BOTTOM_MID, 0, dy);
    }
}

// ============================================================
// Tab 切换与事件回调
// ============================================================
static void switchTab(int idx) {
    if (idx < 0 || idx > 3) return;
    s_curTab = idx;
    for (int i = 0; i < 4; i++) {
        bool on = (i == idx);
        if (on) lv_obj_clear_flag(s_tabs[i], LV_OBJ_FLAG_HIDDEN);
        else    lv_obj_add_flag(s_tabs[i], LV_OBJ_FLAG_HIDDEN);

        lv_obj_set_style_bg_opa(s_navPills[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(s_navIcons[i], lv_color_hex(on ? C_BLUE : C_INK), 0);
        lv_obj_set_style_text_color(s_navLbls[i],  lv_color_hex(on ? C_BLUE : C_DIM), 0);
    }
}

static void ev_navClick(lv_event_t* e)  { switchTab((int)(intptr_t)lv_event_get_user_data(e)); }
static void ev_jumpOut(lv_event_t* e)   { (void)e; switchTab(1); }
static void ev_jumpQueue(lv_event_t* e) { (void)e; switchTab(2); }

static void ev_openWifi(lv_event_t* e) {
    (void)e;
    if (s_wifiPwdMask) lv_obj_add_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);
    lv_scr_load_anim(s_scrWifi, LV_SCR_LOAD_ANIM_MOVE_LEFT, 180, 0, false);
    app_wifi_scan_start();
}

static void ev_closeWifi(lv_event_t* e) {
    (void)e;
    lv_scr_load_anim(s_scrMain, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 180, 0, false);
}

static void ev_wifiRescan(lv_event_t* e) { (void)e; app_wifi_scan_start(); }

static void ev_selectMode(lv_event_t* e) {
    app_set_output_mode((OutputMode)(int)(intptr_t)lv_event_get_user_data(e));
}

static void ev_fallbackSw(lv_event_t* e) {
    (void)e;
    app_set_auto_fallback(lv_obj_has_state(s_swFallback, LV_STATE_CHECKED));
}

static void ev_resendAll(lv_event_t* e) {
    (void)e;
    OutputMode cur = state_snapshot().outputMode;
    app_trigger_resend(cur == OUT_CLOUD_SRV ? OUT_CLOUD_SRV : OUT_PC_PDF);
}

static void showConfirm(const char* msg, int act) {
    if (!s_cfmMask) return;
    s_cfmAct = act;
    lv_label_set_text(s_cfmMsg, msg);
    lv_obj_clear_flag(s_cfmMask, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_cfmMask);
}

static void ev_cfmCancel(lv_event_t* e) {
    (void)e;
    s_cfmAct = 0;
    if (s_cfmMask) lv_obj_add_flag(s_cfmMask, LV_OBJ_FLAG_HIDDEN);
}

static void ev_cfmOk(lv_event_t* e) {
    (void)e;
    int act = s_cfmAct;
    s_cfmAct = 0;
    if (s_cfmMask) lv_obj_add_flag(s_cfmMask, LV_OBJ_FLAG_HIDDEN);
    if (act == 1)      app_reboot();
    else if (act == 2) app_clear_local_jobs();
}

static void ev_clearJobsAsk(lv_event_t* e) { (void)e; showConfirm("确定清空所有暂存面单？", 2); }
static void ev_rebootAsk(lv_event_t* e)    { (void)e; showConfirm("确定要重启云打印盒？", 1); }

static void ev_voiceSw(lv_event_t* e) {
    (void)e;
    bool on = lv_obj_has_state(s_setVoiceSw, LV_STATE_CHECKED);
    app_set_voice(on, cfg_get().voiceVol);
}

static void ev_voiceVol(lv_event_t* e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    app_set_voice(cfg_get().voiceEnabled, (uint8_t)v);
    lv_label_set_text_fmt(s_setVolLbl, "%d%%", v);
}

static void ev_voiceTest(lv_event_t* e) { (void)e; app_voice_test(); }

static void ev_resendOne(lv_event_t* e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx >= 0 && idx < s_qItemCnt) {
        OutputMode cur = state_snapshot().outputMode;
        app_resend_one_job(s_qItems[idx].filename, cur == OUT_CLOUD_SRV ? OUT_CLOUD_SRV : OUT_PC_PDF);
    }
}

static void ev_delOneJob(lv_event_t* e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx >= 0 && idx < s_qItemCnt) app_delete_local_job(s_qItems[idx].filename);
}

static void ev_randDevName(lv_event_t* e) {
    (void)e;
    app_random_devname();
}

static void ev_bright(lv_event_t* e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    app_set_brightness((uint8_t)(v * 255 / 100));
    lv_label_set_text_fmt(s_setBrightLbl, "%d%%", v);
}

static void ev_colorPage(lv_event_t* e) { (void)e; ui_show_color_page(); }

// ============================================================
// 构建 4 个主 Tab
// ============================================================
static void buildTabHome(lv_obj_t* p) {
    // 左侧：晴空蓝环形仪表 + 萌宠小打印机
    s_hmArc = lv_arc_create(p);
    lv_obj_set_size(s_hmArc, 114, 114);
    lv_obj_set_pos(s_hmArc, 18, 22);
    lv_arc_set_rotation(s_hmArc, 135);
    lv_arc_set_bg_angles(s_hmArc, 0, 270);
    lv_arc_set_range(s_hmArc, 0, 100);
    lv_arc_set_value(s_hmArc, 0);
    lv_obj_remove_style(s_hmArc, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(s_hmArc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_hmArc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_hmArc, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_hmArc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_hmArc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_hmArc, lv_color_hex(C_BLUE), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_hmArc, true, LV_PART_INDICATOR);

    buildMascot(s_hmArc);

    s_hmArcLbl = mkLabel(p, F_ZH, C_INK, "待机中");
    lv_obj_set_pos(s_hmArcLbl, 18, 138);
    lv_obj_set_width(s_hmArcLbl, 114);
    lv_obj_set_style_text_align(s_hmArcLbl, LV_TEXT_ALIGN_CENTER, 0);

    // 右侧上：当前输出模式卡片（点击跳输出页）
    lv_obj_t* mCard = mkCard(p, 12, 10);
    lv_obj_set_pos(mCard, 150, 18);
    lv_obj_set_size(mCard, 156, 62);
    lv_obj_set_flex_flow(mCard, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(mCard, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(mCard, 4, 0);
    lv_obj_add_flag(mCard, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(mCard, ev_jumpOut, LV_EVENT_CLICKED, nullptr);

    s_hmModeTitle = mkLabel(mCard, F_ZH, C_INK, "电脑 PDF");

    lv_obj_t* sRow = mkBox(mCard, C_CARD, 0, 0);
    lv_obj_set_size(sRow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(sRow, 5, 0);
    s_hmModeDot = mkBox(sRow, C_GREEN, 4, 0);
    lv_obj_set_size(s_hmModeDot, 7, 7);
    s_hmModeSub = mkLabel(sRow, F_ZH, C_DIM, "在线");

    // 右侧下：今日 + 暂存两张纯白统计卡
    lv_obj_t* cToday = mkCard(p, 12, 6);
    lv_obj_set_pos(cToday, 150, 90);
    lv_obj_set_size(cToday, 74, 68);
    lv_obj_set_flex_flow(cToday, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cToday, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mkLabel(cToday, F_ZH, C_DIM, "今日");
    s_hmTotal = mkLabel(cToday, F_N20, C_INK, "0");

    lv_obj_t* cLoc = mkCard(p, 12, 6);
    lv_obj_set_pos(cLoc, 232, 90);
    lv_obj_set_size(cLoc, 74, 68);
    lv_obj_set_flex_flow(cLoc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cLoc, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(cLoc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cLoc, ev_jumpQueue, LV_EVENT_CLICKED, nullptr);
    mkLabel(cLoc, F_ZH, C_DIM, "暂存");
    s_hmLocal = mkLabel(cLoc, F_N20, C_BLUE, "0");
}

static void buildTabOutput(lv_obj_t* p) {
    // 3 张并排纯白大卡
    const char* icons[3]  = {LV_SYMBOL_USB, LV_SYMBOL_SD_CARD, LV_SYMBOL_UPLOAD};
    const char* titles[3] = {"电脑PDF", "本机暂存", "云端入库"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t* c = mkCard(p, 12, 6);
        lv_obj_set_pos(c, 10 + i * 102, 10);
        lv_obj_set_size(c, 96, 112);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, ev_selectMode, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        // 右上角晴空蓝小勾徽章（选中时显示）
        lv_obj_t* chk = mkBox(c, C_BLUE, 9, 0);
        lv_obj_set_size(chk, 18, 18);
        lv_obj_align(chk, LV_ALIGN_TOP_RIGHT, 0, 0);
        lv_obj_t* cl = mkLabel(chk, &lv_font_montserrat_14, C_CARD, LV_SYMBOL_OK);
        lv_obj_center(cl);
        lv_obj_add_flag(chk, LV_OBJ_FLAG_HIDDEN);
        s_outChecks[i] = chk;

        lv_obj_t* ic = mkLabel(c, F_N20, C_INK, icons[i]);
        lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 14);

        lv_obj_t* tt = mkLabel(c, F_ZH, C_INK, titles[i]);
        lv_obj_align(tt, LV_ALIGN_CENTER, 0, 8);

        if (i == 1) {
            s_outLocBar = lv_bar_create(c);
            lv_obj_set_size(s_outLocBar, 72, 6);
            lv_obj_align(s_outLocBar, LV_ALIGN_BOTTOM_MID, 0, -22);
            lv_bar_set_range(s_outLocBar, 0, 100);
            lv_obj_set_style_bg_color(s_outLocBar, lv_color_hex(C_TRACK), LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_outLocBar, lv_color_hex(C_BLUE), LV_PART_INDICATOR);
        }

        s_outSub[i] = mkLabel(c, F_ZH, C_DIM, "--");
        lv_obj_align(s_outSub[i], LV_ALIGN_BOTTOM_MID, 0, -2);
        s_outCards[i] = c;
    }

    // 底部：离线自动暂存开关卡
    lv_obj_t* row = mkCard(p, 10, 8);
    lv_obj_set_pos(row, 10, 130);
    lv_obj_set_size(row, 300, 38);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mkLabel(row, F_ZH, C_INK, "离线自动暂存本机");

    s_swFallback = lv_switch_create(row);
    lv_obj_set_size(s_swFallback, 42, 22);
    lv_obj_set_style_bg_color(s_swFallback, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_swFallback, lv_color_hex(C_BLUE), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_swFallback, ev_fallbackSw, LV_EVENT_VALUE_CHANGED, nullptr);
}

static void buildTabQueue(lv_obj_t* p) {
    s_qSummary = mkLabel(p, F_ZH, C_DIM, "本机暂存 0 票");
    lv_obj_set_pos(s_qSummary, 12, 6);

    s_qList = mkBox(p, C_BG, 0, 0);
    lv_obj_set_pos(s_qList, 10, 26);
    lv_obj_set_size(s_qList, 300, 96);
    lv_obj_add_flag(s_qList, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_qList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_qList, 6, 0);

    // 底部留出 14px 安全隔离带，且去掉外扩热区防误触底部 Dock
    lv_obj_t* b1 = mkPillBtn(p, "全部补发", C_BLUE, C_CARD, C_BLUE);
    lv_obj_set_ext_click_area(b1, 0);
    lv_obj_set_pos(b1, 10, 128); lv_obj_set_size(b1, 145, 32);
    lv_obj_add_event_cb(b1, ev_resendAll, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* b2 = mkPillBtn(p, "清空队列", C_CARD, C_RED, C_RED);
    lv_obj_set_ext_click_area(b2, 0);
    lv_obj_set_pos(b2, 165, 128); lv_obj_set_size(b2, 145, 32);
    lv_obj_add_event_cb(b2, ev_clearJobsAsk, LV_EVENT_CLICKED, nullptr);
}

static void buildTabSettings(lv_obj_t* p) {
    // 可平滑上下滚动的卡片列表，彻底远离底部 Dock 防误触
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(p, 8, 0);
    lv_obj_set_style_pad_bottom(p, 16, 0);
    lv_obj_set_style_pad_row(p, 8, 0);

    // 1) WiFi 配网
    {
        lv_obj_t* r = mkCard(p, 10, 8);
        lv_obj_set_size(r, LV_PCT(100), 38);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        s_setWifiSub = mkLabel(r, F_ZH, C_INK, "WiFi: --");
        lv_label_set_long_mode(s_setWifiSub, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(s_setWifiSub, 195);
        lv_obj_t* bWifi = mkPillBtn(r, "配网", C_BLUE, C_CARD, C_BLUE);
        lv_obj_set_ext_click_area(bWifi, 2);
        lv_obj_set_size(bWifi, 68, 26);
        lv_obj_add_event_cb(bWifi, ev_openWifi, LV_EVENT_CLICKED, nullptr);
    }

    // 2) 蓝牙名（随机 xiaozhu_***）
    {
        lv_obj_t* r = mkCard(p, 10, 8);
        lv_obj_set_size(r, LV_PCT(100), 38);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        s_setDevLbl = mkLabel(r, F_ZH, C_INK, "蓝牙名: xiaozhu_000");
        lv_label_set_long_mode(s_setDevLbl, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(s_setDevLbl, 200);
        lv_obj_t* bRnd = mkPillBtn(r, "随机", C_BLUE, C_CARD, C_BLUE);
        lv_obj_set_ext_click_area(bRnd, 2);
        lv_obj_set_size(bRnd, 68, 26);
        lv_obj_add_event_cb(bRnd, ev_randDevName, LV_EVENT_CLICKED, nullptr);
    }

    // 3) 语音播报开关 + 试音
    {
        lv_obj_t* r = mkCard(p, 10, 8);
        lv_obj_set_size(r, LV_PCT(100), 38);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        mkLabel(r, F_ZH, C_INK, "语音提醒");

        lv_obj_t* right = mkBox(r, C_CARD, 0, 0);
        lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(right, 8, 0);

        lv_obj_t* bTest = mkPillBtn(right, "试音", C_BG, C_BLUE, C_BLUE);
        lv_obj_set_ext_click_area(bTest, 2);
        lv_obj_set_size(bTest, 54, 24);
        lv_obj_add_event_cb(bTest, ev_voiceTest, LV_EVENT_CLICKED, nullptr);

        s_setVoiceSw = lv_switch_create(right);
        lv_obj_set_size(s_setVoiceSw, 42, 22);
        lv_obj_set_style_bg_color(s_setVoiceSw, lv_color_hex(C_TRACK), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_setVoiceSw, lv_color_hex(C_BLUE), LV_PART_INDICATOR | LV_STATE_CHECKED);
        if (cfg_get().voiceEnabled) lv_obj_add_state(s_setVoiceSw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(s_setVoiceSw, ev_voiceSw, LV_EVENT_VALUE_CHANGED, nullptr);
    }

    // 4) 音量滑块
    {
        lv_obj_t* r = mkCard(p, 10, 8);
        lv_obj_set_size(r, LV_PCT(100), 36);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        mkLabel(r, F_ZH, C_INK, "音量");

        lv_obj_t* sl = lv_slider_create(r);
        lv_obj_set_size(sl, 165, 8);
        int vol = cfg_get().voiceVol;
        lv_slider_set_range(sl, 0, 100);
        lv_slider_set_value(sl, vol, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_TRACK), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_BLUE), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_CARD), LV_PART_KNOB);
        lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
        lv_obj_set_style_border_color(sl, lv_color_hex(C_BLUE), LV_PART_KNOB);
        lv_obj_add_event_cb(sl, ev_voiceVol, LV_EVENT_VALUE_CHANGED, nullptr);

        s_setVolLbl = mkLabel(r, F_ZH, C_DIM, "70%");
        lv_label_set_text_fmt(s_setVolLbl, "%d%%", vol);
    }

    // 5) 亮度滑块
    {
        lv_obj_t* r = mkCard(p, 10, 8);
        lv_obj_set_size(r, LV_PCT(100), 36);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        mkLabel(r, F_ZH, C_INK, "亮度");

        lv_obj_t* sl = lv_slider_create(r);
        lv_obj_set_size(sl, 165, 8);
        int pct = display_getBrightness() * 100 / 255;
        lv_slider_set_range(sl, 15, 100);
        lv_slider_set_value(sl, pct, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_TRACK), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_BLUE), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(C_CARD), LV_PART_KNOB);
        lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
        lv_obj_set_style_border_color(sl, lv_color_hex(C_BLUE), LV_PART_KNOB);
        lv_obj_add_event_cb(sl, ev_bright, LV_EVENT_VALUE_CHANGED, nullptr);

        s_setBrightLbl = mkLabel(r, F_ZH, C_DIM, "78%");
        lv_label_set_text_fmt(s_setBrightLbl, "%d%%", pct);
    }

    // 6) 底部工具（需向下滑才看到，且点重启弹二次确认框，彻底杜绝误触）
    {
        lv_obj_t* bar = mkBox(p, C_BG, 0, 0);
        lv_obj_set_size(bar, LV_PCT(100), 32);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(bar, 8, 0);

        lv_obj_t* b1 = mkPillBtn(bar, "屏幕测试", C_CARD, C_INK, C_BORDER);
        lv_obj_set_ext_click_area(b1, 0);
        lv_obj_set_flex_grow(b1, 1); lv_obj_set_height(b1, LV_PCT(100));
        lv_obj_add_event_cb(b1, ev_colorPage, LV_EVENT_CLICKED, nullptr);

        lv_obj_t* b2 = mkPillBtn(bar, "重启设备", C_CARD, C_RED, C_RED);
        lv_obj_set_ext_click_area(b2, 0);
        lv_obj_set_flex_grow(b2, 1); lv_obj_set_height(b2, LV_PCT(100));
        lv_obj_add_event_cb(b2, ev_rebootAsk, LV_EVENT_CLICKED, nullptr);
    }
}

static void buildConfirmModal() {
    s_cfmMask = mkBox(s_scrMain, C_INK, 0, 0);
    lv_obj_set_pos(s_cfmMask, 0, 0);
    lv_obj_set_size(s_cfmMask, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_opa(s_cfmMask, LV_OPA_50, 0);
    lv_obj_add_flag(s_cfmMask, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_cfmMask, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* dlg = mkCard(s_cfmMask, 14, 14);
    lv_obj_set_size(dlg, 240, 112);
    lv_obj_center(dlg);
    lv_obj_set_flex_flow(dlg, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(dlg, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_cfmMsg = mkLabel(dlg, F_ZH, C_INK, "确定执行？");
    lv_obj_set_style_text_align(s_cfmMsg, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t* row = mkBox(dlg, C_CARD, 0, 0);
    lv_obj_set_size(row, LV_PCT(100), 34);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);

    lv_obj_t* bNo = mkPillBtn(row, "取消", C_BG, C_INK, C_BORDER);
    lv_obj_set_flex_grow(bNo, 1); lv_obj_set_height(bNo, LV_PCT(100));
    lv_obj_add_event_cb(bNo, ev_cfmCancel, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* bYes = mkPillBtn(row, "确认", C_RED, C_CARD, C_RED);
    lv_obj_set_flex_grow(bYes, 1); lv_obj_set_height(bYes, LV_PCT(100));
    lv_obj_add_event_cb(bYes, ev_cfmOk, LV_EVENT_CLICKED, nullptr);
}

static void buildMain() {
    s_scrMain = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_scrMain, lv_color_hex(C_BG), 0);
    lv_obj_clear_flag(s_scrMain, LV_OBJ_FLAG_SCROLLABLE);

    // ---- 顶栏 (26px) ----
    lv_obj_t* top = mkBox(s_scrMain, C_BG, 0, 0);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_size(top, SCREEN_W, 26);
    lv_obj_set_style_pad_hor(top, 10, 0);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t* wbox = mkBox(top, C_BG, 0, 0);
    lv_obj_set_size(wbox, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wbox, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wbox, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(wbox, 5, 0);
    lv_obj_add_flag(wbox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(wbox, ev_openWifi, LV_EVENT_CLICKED, nullptr);

    s_topWifiDot = mkBox(wbox, C_RED, 4, 0);
    lv_obj_set_size(s_topWifiDot, 8, 8);
    s_topIp = mkLabel(wbox, F_ZH, C_INK, "未连接");

    s_topBlePill = mkBox(top, C_CARD_SEL, 10, 0);
    lv_obj_set_size(s_topBlePill, LV_SIZE_CONTENT, 20);
    lv_obj_set_style_pad_hor(s_topBlePill, 8, 0);
    s_topBleTxt = mkLabel(s_topBlePill, F_ZH, C_BLUE, "HM-A300");
    lv_obj_center(s_topBleTxt);

    s_topClock = mkLabel(top, F_ZH, C_INK, "--:--");

    // ---- 内容区 (y=26, h=174) ----
    for (int i = 0; i < 4; i++) {
        s_tabs[i] = mkBox(s_scrMain, C_BG, 0, 0);
        lv_obj_set_pos(s_tabs[i], 0, 26);
        lv_obj_set_size(s_tabs[i], SCREEN_W, SCREEN_H - 26 - 40);
    }
    buildTabHome(s_tabs[0]);
    buildTabOutput(s_tabs[1]);
    buildTabQueue(s_tabs[2]);
    buildTabSettings(s_tabs[3]);

    // ---- 底部纯白 Dock 栏 (y=200, h=40) ----
    lv_obj_t* nav = mkBox(s_scrMain, C_CARD, 0, 0);
    lv_obj_set_pos(nav, 0, SCREEN_H - 40);
    lv_obj_set_size(nav, SCREEN_W, 40);
    lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(nav, 1, 0);
    lv_obj_set_style_border_color(nav, lv_color_hex(C_BORDER), 0);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_hor(nav, 6, 0);
    lv_obj_set_style_pad_ver(nav, 4, 0);

    const char* navIcons[4] = {LV_SYMBOL_HOME, LV_SYMBOL_UPLOAD, LV_SYMBOL_LIST, LV_SYMBOL_SETTINGS};
    const char* navNames[4] = {"首页", "输出", "队列", "设置"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t* pill = mkBox(nav, C_CARD_SEL, 14, 0);
        lv_obj_set_flex_grow(pill, 1);
        lv_obj_set_height(pill, LV_PCT(100));
        lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(pill, 4, 0);
        lv_obj_add_flag(pill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(pill, ev_navClick, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        s_navIcons[i] = mkLabel(pill, &lv_font_montserrat_14, C_INK, navIcons[i]);
        s_navLbls[i]  = mkLabel(pill, F_ZH, C_DIM, navNames[i]);
        s_navPills[i] = pill;
    }

    switchTab(0);
    buildConfirmModal();
    lv_timer_create(mascot_anim_timer, 200, nullptr);
}

// ============================================================
// WiFi 扫描与虚拟键盘配网独立页
// ============================================================
static void ev_wifiPickAp(lv_event_t* e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_scanListCnt) return;
    strncpy(s_pickSsid, s_scanList[idx].ssid, sizeof(s_pickSsid) - 1);
    s_pickSsid[sizeof(s_pickSsid) - 1] = 0;

    if (!s_scanList[idx].secured) {
        app_wifi_connect(s_pickSsid, "");
        return;
    }
    lv_label_set_text_fmt(s_wifiPwdSsid, "WiFi: %s", s_pickSsid);
    lv_textarea_set_text(s_wifiTa, "");
    lv_obj_clear_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);
}

static void ev_wifiCancelPwd(lv_event_t* e) {
    (void)e;
    lv_obj_add_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);
}

static void ev_wifiToggleEye(lv_event_t* e) {
    (void)e;
    lv_textarea_set_password_mode(s_wifiTa, !lv_textarea_get_password_mode(s_wifiTa));
}

static void ev_wifiKbEvent(lv_event_t* e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        const char* pass = lv_textarea_get_text(s_wifiTa);
        lv_obj_add_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);
        app_wifi_connect(s_pickSsid, pass);
    } else if (code == LV_EVENT_CANCEL) {
        lv_obj_add_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);
    }
}

static void rebuildWifiList() {
    if (!s_wifiList) return;
    lv_obj_clean(s_wifiList);
    s_scanListCnt = app_wifi_get_scan(s_scanList, WIFI_SCAN_MAX);
    if (s_scanListCnt == 0) {
        lv_obj_t* l = mkLabel(s_wifiList, F_ZH, C_DIM, "点右上角刷新扫描 2.4G WiFi");
        lv_obj_center(l);
        return;
    }
    for (int i = 0; i < s_scanListCnt; i++) {
        lv_obj_t* row = mkCard(s_wifiList, 10, 6);
        lv_obj_set_size(row, LV_PCT(100), 34);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, ev_wifiPickAp, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        lv_obj_t* ss = mkLabel(row, F_ZH, C_INK, s_scanList[i].ssid);
        lv_label_set_long_mode(ss, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(ss, 200);

        int rssi = (int)s_scanList[i].rssi;
        int pct  = (rssi >= -50) ? 100 : (rssi <= -100 ? 0 : 2 * (rssi + 100));
        char sig[20];
        snprintf(sig, sizeof(sig), "%d%% %s", pct, s_scanList[i].secured ? "锁" : "开");
        mkLabel(row, F_ZH, C_BLUE, sig);
    }
}

static void buildWifiPage() {
    s_scrWifi = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(s_scrWifi, lv_color_hex(C_BG), 0);
    lv_obj_clear_flag(s_scrWifi, LV_OBJ_FLAG_SCROLLABLE);

    // 顶栏
    lv_obj_t* hdr = mkBox(s_scrWifi, C_CARD, 0, 0);
    lv_obj_set_pos(hdr, 0, 0); lv_obj_set_size(hdr, SCREEN_W, 34);
    lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(hdr, 1, 0);
    lv_obj_set_style_border_color(hdr, lv_color_hex(C_BORDER), 0);

    lv_obj_t* back = mkPillBtn(hdr, "返回", C_BG, C_INK, C_BORDER);
    lv_obj_set_size(back, 56, 24);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_add_event_cb(back, ev_closeWifi, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* title = mkLabel(hdr, F_ZH, C_INK, "连接 WiFi");
    lv_obj_center(title);

    s_wifiSpin = lv_spinner_create(hdr, 1000, 60);
    lv_obj_set_size(s_wifiSpin, 20, 20);
    lv_obj_align(s_wifiSpin, LV_ALIGN_RIGHT_MID, -68, 0);
    lv_obj_set_style_arc_width(s_wifiSpin, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_wifiSpin, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_wifiSpin, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_wifiSpin, lv_color_hex(C_BLUE), LV_PART_INDICATOR);
    lv_obj_add_flag(s_wifiSpin, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* ref = mkPillBtn(hdr, "刷新", C_BLUE, C_CARD, C_BLUE);
    lv_obj_set_size(ref, 54, 24);
    lv_obj_align(ref, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_add_event_cb(ref, ev_wifiRescan, LV_EVENT_CLICKED, nullptr);

    s_wifiMsgLbl = mkLabel(s_scrWifi, F_ZH, C_DIM, "点击网络输入密码");
    lv_obj_set_pos(s_wifiMsgLbl, 12, 38);

    s_wifiList = mkBox(s_scrWifi, C_BG, 0, 0);
    lv_obj_set_pos(s_wifiList, 10, 58);
    lv_obj_set_size(s_wifiList, 300, 176);
    lv_obj_add_flag(s_wifiList, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_wifiList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_wifiList, 6, 0);

    // ---- 密码输入 + LVGL 虚拟键盘覆盖层 ----
    s_wifiPwdMask = mkBox(s_scrWifi, C_BG, 0, 0);
    lv_obj_set_pos(s_wifiPwdMask, 0, 34);
    lv_obj_set_size(s_wifiPwdMask, SCREEN_W, SCREEN_H - 34);
    lv_obj_add_flag(s_wifiPwdMask, LV_OBJ_FLAG_HIDDEN);

    s_wifiPwdSsid = mkLabel(s_wifiPwdMask, F_ZH, C_INK, "WiFi:");
    lv_obj_set_pos(s_wifiPwdSsid, 10, 4);

    lv_obj_t* bCancel = mkPillBtn(s_wifiPwdMask, "取消", C_CARD, C_DIM, C_BORDER);
    lv_obj_set_pos(bCancel, 260, 2); lv_obj_set_size(bCancel, 50, 22);
    lv_obj_add_event_cb(bCancel, ev_wifiCancelPwd, LV_EVENT_CLICKED, nullptr);

    s_wifiTa = lv_textarea_create(s_wifiPwdMask);
    lv_obj_set_pos(s_wifiTa, 10, 28);
    lv_obj_set_size(s_wifiTa, 248, 32);
    lv_textarea_set_one_line(s_wifiTa, true);
    lv_textarea_set_password_mode(s_wifiTa, true);
    lv_textarea_set_placeholder_text(s_wifiTa, "输入密码");
    lv_obj_set_style_text_font(s_wifiTa, F_ZH, 0);
    lv_obj_set_style_bg_color(s_wifiTa, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_border_color(s_wifiTa, lv_color_hex(C_BLUE), 0);
    lv_obj_set_style_radius(s_wifiTa, 8, 0);
    lv_obj_set_style_pad_top(s_wifiTa, 5, 0);

    lv_obj_t* bEye = mkPillBtn(s_wifiPwdMask, "显", C_CARD, C_BLUE, C_BORDER);
    lv_obj_set_pos(bEye, 264, 28); lv_obj_set_size(bEye, 46, 32);
    lv_obj_add_event_cb(bEye, ev_wifiToggleEye, LV_EVENT_CLICKED, nullptr);

    s_wifiKb = lv_keyboard_create(s_wifiPwdMask);
    lv_obj_set_pos(s_wifiKb, 0, 66);
    lv_obj_set_size(s_wifiKb, SCREEN_W, 140);
    lv_keyboard_set_textarea(s_wifiKb, s_wifiTa);
    lv_obj_set_style_bg_color(s_wifiKb, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_wifiKb, lv_color_hex(C_CARD), LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_wifiKb, lv_color_hex(C_INK), LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_wifiKb, 1, LV_PART_ITEMS);
    lv_obj_set_style_border_color(s_wifiKb, lv_color_hex(C_BORDER), LV_PART_ITEMS);
    lv_obj_set_style_radius(s_wifiKb, 6, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_wifiKb, ev_wifiKbEvent, LV_EVENT_ALL, nullptr);
}

// ============================================================
// 队列列表刷新
// ============================================================
static void rebuildQueueList() {
    if (!s_qList) return;
    lv_obj_clean(s_qList);
    s_qItemCnt = storage_list(s_qItems, STORAGE_LIST_MAX);

    if (s_qItemCnt == 0) {
        lv_obj_t* empty = mkLabel(s_qList, F_ZH, C_DIM, "暂无暂存任务");
        lv_obj_center(empty);
        return;
    }

    for (int i = 0; i < s_qItemCnt; i++) {
        lv_obj_t* row = mkCard(s_qList, 10, 6);
        lv_obj_set_size(row, LV_PCT(100), 34);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        char info[48];
        snprintf(info, sizeof(info), "#%04lu · %.1fKB",
                 (unsigned long)s_qItems[i].id, s_qItems[i].bytes / 1024.0);
        mkLabel(row, F_ZH, C_INK, info);

        lv_obj_t* btns = mkBox(row, C_CARD, 0, 0);
        lv_obj_set_size(btns, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(btns, 6, 0);

        lv_obj_t* bSend = mkPillBtn(btns, "补发", C_BLUE, C_CARD, C_BLUE);
        lv_obj_set_size(bSend, 52, 22);
        lv_obj_add_event_cb(bSend, ev_resendOne, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        lv_obj_t* bDel = mkPillBtn(btns, "删", C_CARD, C_RED, C_RED);
        lv_obj_set_size(bDel, 34, 22);
        lv_obj_add_event_cb(bDel, ev_delOneJob, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
}

// ============================================================
// 屏幕测试页（单色 / 灰阶 / 反色 / 触摸坐标）
// ============================================================
struct ColorItem { uint32_t hex; const char* en; const char* cn; };
static const ColorItem kColors[8] = {
    {0xFF0000, "RED", "红"}, {0x00FF00, "GREEN", "绿"}, {0x0000FF, "BLUE", "蓝"},
    {0xFFFFFF, "WHITE", "白"}, {0x000000, "BLACK", "黑"}, {0x00FFFF, "CYAN", "青"},
    {0xFF00FF, "MAGENTA", "品红"}, {0xFFFF00, "YELLOW", "黄"},
};
#define COLOR_PAGES 9

static uint32_t contrastOn(uint32_t hex) {
    uint32_t r = (hex >> 16) & 0xFF, g = (hex >> 8) & 0xFF, b = hex & 0xFF;
    return ((r * 299 + g * 587 + b * 114) / 1000 > 128) ? 0x101010 : 0xFFFFFF;
}

static void ui_color_sync_inv_btn() {
    if (!s_colInv) return;
    lv_obj_t* l = lv_obj_get_child(s_colInv, 0);
    if (l) lv_label_set_text(l, display_get_invert() ? "反色:开" : "反色:关");
}

static void ev_colorInvert(lv_event_t* e) { (void)e; display_toggle_invert(); ui_color_sync_inv_btn(); }
static void ev_colorTap(lv_event_t* e)    { (void)e; ui_color_apply((s_colIdx + 1) % COLOR_PAGES); }
static void ev_colorBack(lv_event_t* e)   { (void)e; lv_scr_load(s_scrMain); }

static void color_tp_timer(lv_timer_t* t) {
    (void)t;
    if (!s_colTP || lv_scr_act() != s_scrColor) return;
    uint16_t x = 0, y = 0; uint32_t n = 0;
    display_touch_stat(&x, &y, &n);
    static uint32_t ln = 0xFFFFFFFF; static uint16_t lx = 0xFFFF, ly = 0xFFFF;
    if (n == ln && x == lx && y == ly) return;
    ln = n; lx = x; ly = y;
    if (n == 0) lv_label_set_text(s_colTP, "点屏幕看坐标");
    else        lv_label_set_text_fmt(s_colTP, "x=%u y=%u (%u)", (unsigned)x, (unsigned)y, (unsigned)n);
}

static void buildColorPage() {
    s_scrColor = lv_obj_create(nullptr);
    lv_obj_set_style_bg_opa(s_scrColor, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_scrColor, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_scrColor, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_scrColor, ev_colorTap, LV_EVENT_CLICKED, nullptr);

    s_colTip  = mkLabel(s_scrColor, F_ZH, C_INK, "点屏幕换下一色");
    lv_obj_align(s_colTip, LV_ALIGN_TOP_MID, 0, 6);
    s_colTP   = mkLabel(s_scrColor, F_ZH, C_INK, "点屏幕看坐标");
    lv_obj_align(s_colTP, LV_ALIGN_TOP_MID, 0, 24);
    lv_timer_create(color_tp_timer, 150, nullptr);

    s_colName = mkLabel(s_scrColor, F_N28, C_INK, "RED");
    lv_obj_align(s_colName, LV_ALIGN_CENTER, 0, -14);
    s_colSub  = mkLabel(s_scrColor, F_ZH, C_INK, "红");
    lv_obj_align(s_colSub, LV_ALIGN_CENTER, 0, 22);

    s_colGray = mkBox(s_scrColor, 0, 0, 0);
    lv_obj_set_style_bg_opa(s_colGray, LV_OPA_TRANSP, 0);
    lv_obj_set_size(s_colGray, 320, 56);
    lv_obj_align(s_colGray, LV_ALIGN_TOP_MID, 0, 52);
    for (int i = 0; i < 16; i++) {
        uint8_t v = (uint8_t)(i * 255 / 15);
        lv_obj_t* g = mkBox(s_colGray, ((uint32_t)v << 16) | ((uint32_t)v << 8) | v, 0, 0);
        lv_obj_set_size(g, 20, 56); lv_obj_set_pos(g, i * 20, 0);
    }
    lv_obj_add_flag(s_colGray, LV_OBJ_FLAG_HIDDEN);

    s_colInv = mkPillBtn(s_scrColor, "反色:开", C_CARD, C_INK, C_BORDER);
    lv_obj_set_size(s_colInv, 88, 32);
    lv_obj_align(s_colInv, LV_ALIGN_BOTTOM_LEFT, 14, -8);
    lv_obj_add_event_cb(s_colInv, ev_colorInvert, LV_EVENT_CLICKED, nullptr);

    s_colBack = mkPillBtn(s_scrColor, "返回", C_CARD, C_INK, C_BORDER);
    lv_obj_set_size(s_colBack, 88, 32);
    lv_obj_align(s_colBack, LV_ALIGN_BOTTOM_RIGHT, -20, -8);
    lv_obj_add_event_cb(s_colBack, ev_colorBack, LV_EVENT_CLICKED, nullptr);
}

void ui_color_apply(int idx) {
    s_colIdx = (idx + COLOR_PAGES) % COLOR_PAGES;
    if (s_colIdx >= 8) {
        lv_obj_set_style_bg_color(s_scrColor, lv_color_black(), 0);
        lv_obj_clear_flag(s_colGray, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(s_colName, lv_color_white(), 0);
        lv_label_set_text(s_colName, "GRAY");
        lv_obj_align(s_colName, LV_ALIGN_BOTTOM_MID, 0, -46);
        lv_obj_set_style_text_color(s_colSub, lv_color_white(), 0);
        lv_label_set_text(s_colSub, "灰阶 9/9");
        lv_obj_align(s_colSub, LV_ALIGN_BOTTOM_MID, 0, -24);
        ui_color_sync_inv_btn();
        return;
    }
    const ColorItem& c = kColors[s_colIdx];
    uint32_t fg = contrastOn(c.hex);
    lv_obj_set_style_bg_color(s_scrColor, lv_color_hex(c.hex), 0);
    lv_obj_add_flag(s_colGray, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(s_colName, lv_color_hex(fg), 0);
    lv_label_set_text(s_colName, c.en);
    lv_obj_align(s_colName, LV_ALIGN_CENTER, 0, -14);
    lv_obj_set_style_text_color(s_colSub, lv_color_hex(fg), 0);
    lv_label_set_text_fmt(s_colSub, "%s %d/9", c.cn, s_colIdx + 1);
    lv_obj_align(s_colSub, LV_ALIGN_CENTER, 0, 22);
    lv_obj_set_style_text_color(s_colTip, lv_color_hex(fg), 0);
    lv_obj_set_style_text_color(s_colTP, lv_color_hex(fg), 0);
    ui_color_sync_inv_btn();
}

void ui_show_color_page() {
    if (!s_scrColor) return;
    ui_color_apply(0);
    lv_scr_load(s_scrColor);
}

// ============================================================
// 初始化与周期差量刷新
// ============================================================
void ui_init() {
    buildMain();
    buildWifiPage();
    buildColorPage();
    lv_scr_load(s_scrMain);
}

void ui_update() {
    static uint32_t lastMs = 0;
    uint32_t now = millis();
    if (now - lastMs < 120) return;
    lastMs = now;

    AppState s = state_snapshot();

    // ---- 顶栏 & 设置页 WiFi ----
    static int8_t lWifi = -1, lBle = -1;
    static uint8_t lHH = 0xFE, lMM = 0xFE;
    static char lDev[20] = {0}, lSsid[33] = {0};

    if ((int8_t)s.wifiUp != lWifi || strcmp(lSsid, s.ssid) != 0) {
        lWifi = (int8_t)s.wifiUp;
        strncpy(lSsid, s.ssid, sizeof(lSsid) - 1);
        lv_obj_set_style_bg_color(s_topWifiDot, lv_color_hex(s.wifiUp ? C_GREEN : C_RED), 0);
        lv_label_set_text(s_topIp, s.wifiUp ? s.ip : "未连WiFi");
        if (s_setWifiSub) {
            lv_label_set_text_fmt(s_setWifiSub, "WiFi: %s", s.wifiUp ? s.ssid : "未连接");
        }
    }
    if ((int8_t)s.bleConn != lBle || strcmp(lDev, s.devName) != 0) {
        lBle = (int8_t)s.bleConn;
        strncpy(lDev, s.devName, sizeof(lDev) - 1);
        lv_label_set_text_fmt(s_topBleTxt, "%s%s", s.bleConn ? "* " : "", s.devName);
        lv_obj_set_style_bg_color(s_topBlePill, lv_color_hex(s.bleConn ? C_BLUE : C_CARD_SEL), 0);
        lv_obj_set_style_text_color(s_topBleTxt, lv_color_hex(s.bleConn ? C_CARD : C_BLUE), 0);
        if (s_setDevLbl) lv_label_set_text_fmt(s_setDevLbl, "蓝牙名: %s", s.devName);
    }
    if (s.clockHH != lHH || s.clockMM != lMM) {
        lHH = s.clockHH; lMM = s.clockMM;
        if (s.clockHH == 0xFF) lv_label_set_text(s_topClock, "--:--");
        else lv_label_set_text_fmt(s_topClock, "%02u:%02u", (unsigned)s.clockHH, (unsigned)s.clockMM);
    }

    // ---- 输出路由状态同步 ----
    static int8_t lMode = -1, lPc = -1, lCloud = -1, lFb = -1;
    if ((int8_t)s.outputMode != lMode || (int8_t)s.pcOnline != lPc ||
        (int8_t)s.cloudOnline != lCloud || (int8_t)s.autoFallback != lFb) {
        lMode = (int8_t)s.outputMode; lPc = (int8_t)s.pcOnline;
        lCloud = (int8_t)s.cloudOnline; lFb = (int8_t)s.autoFallback;

        lv_label_set_text(s_hmModeTitle, output_mode_name(s.outputMode));
        if (s.outputMode == OUT_LOCAL_CACHE) {
            lv_obj_set_style_bg_color(s_hmModeDot, lv_color_hex(C_BLUE), 0);
            lv_label_set_text(s_hmModeSub, "本机就绪");
        } else {
            bool on = (s.outputMode == OUT_PC_PDF) ? s.pcOnline : s.cloudOnline;
            lv_obj_set_style_bg_color(s_hmModeDot, lv_color_hex(on ? C_GREEN : C_RED), 0);
            lv_label_set_text(s_hmModeSub, on ? "在线" : (s.autoFallback ? "离线转存" : "离线"));
        }

        for (int i = 0; i < 3; i++) {
            bool sel = ((int)s.outputMode == i);
            lv_obj_set_style_bg_color(s_outCards[i], lv_color_hex(sel ? C_CARD_SEL : C_CARD), 0);
            lv_obj_set_style_border_color(s_outCards[i], lv_color_hex(sel ? C_BLUE : C_BORDER), 0);
            lv_obj_set_style_border_width(s_outCards[i], sel ? 2 : 1, 0);
            if (sel) lv_obj_clear_flag(s_outChecks[i], LV_OBJ_FLAG_HIDDEN);
            else     lv_obj_add_flag(s_outChecks[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(s_outSub[0], s.pcOnline ? "在线" : "离线");
        lv_obj_set_style_text_color(s_outSub[0], lv_color_hex(s.pcOnline ? C_GREEN : C_DIM), 0);
        lv_label_set_text(s_outSub[2], s.cloudOnline ? "在线" : "离线");
        lv_obj_set_style_text_color(s_outSub[2], lv_color_hex(s.cloudOnline ? C_GREEN : C_DIM), 0);

        if (s.autoFallback) lv_obj_add_state(s_swFallback, LV_STATE_CHECKED);
        else                lv_obj_clear_state(s_swFallback, LV_STATE_CHECKED);
    }

    // ---- 首页环形仪表与吉祥物动画状态 ----
    static uint8_t lPhase = 0xFF;
    static uint32_t lBytes = 0xFFFFFFFF;
    if ((uint8_t)s.phase != lPhase || s.rxBytes != lBytes) {
        lPhase = (uint8_t)s.phase;
        lBytes = s.rxBytes;
        s_mascotBusy = (s.phase == PH_RX || s.phase == PH_TX || s.phase == PH_SAVE || s.phase == PH_RESEND);

        int val = 0;
        uint32_t arcCol = C_BLUE;
        if (s.phase == PH_DONE) { val = 100; arcCol = C_GREEN; }
        else if (s.phase == PH_FAIL) { val = 100; arcCol = C_RED; }
        else if (s_mascotBusy) { val = 70; arcCol = C_BLUE; }

        lv_obj_set_style_arc_color(s_hmArc, lv_color_hex(arcCol), LV_PART_INDICATOR);
        lv_arc_set_value(s_hmArc, val);

        if (s.rxBytes > 0 && s_mascotBusy) {
            lv_label_set_text_fmt(s_hmArcLbl, "%.1f KB", s.rxBytes / 1024.0);
        } else if (s.note[0]) {
            lv_label_set_text(s_hmArcLbl, s.note);
        } else {
            lv_label_set_text(s_hmArcLbl, "等待打印");
        }
    }

    // ---- 统计与本机暂存队列 ----
    static uint32_t lTot = 0xFFFFFFFF;
    static uint16_t lLoc = 0xFFFF;
    static uint8_t  lVer = 0xFF;
    if (s.todayTotal != lTot) { lTot = s.todayTotal; lv_label_set_text_fmt(s_hmTotal, "%lu", (unsigned long)s.todayTotal); }
    if (s.localCount != lLoc || s.localListVer != lVer) {
        lLoc = s.localCount; lVer = s.localListVer;
        lv_label_set_text_fmt(s_hmLocal, "%u", (unsigned)s.localCount);
        lv_label_set_text_fmt(s_outSub[1], "%u 票", (unsigned)s.localCount);
        int usedPct = s.localTotalKB ? (int)(s.localUsedKB * 100 / s.localTotalKB) : 0;
        if (s_outLocBar) lv_bar_set_value(s_outLocBar, usedPct, LV_ANIM_ON);
        lv_label_set_text_fmt(s_qSummary, "本机暂存 %u 票 · %.1f/%.1f MB",
                              (unsigned)s.localCount, s.localUsedKB / 1024.0, s.localTotalKB / 1024.0);
        rebuildQueueList();
    }

    // ---- WiFi 扫描页状态同步 ----
    static int8_t lScan = -1;
    static uint8_t lScanVer = 0xFF;
    static char lWMsg[32] = {0};
    if ((int8_t)s.wifiScanning != lScan) {
        lScan = (int8_t)s.wifiScanning;
        if (s.wifiScanning) lv_obj_clear_flag(s_wifiSpin, LV_OBJ_FLAG_HIDDEN);
        else                lv_obj_add_flag(s_wifiSpin, LV_OBJ_FLAG_HIDDEN);
    }
    if (s.wifiScanVer != lScanVer) {
        lScanVer = s.wifiScanVer;
        rebuildWifiList();
    }
    if (strcmp(lWMsg, s.wifiMsg) != 0) {
        strncpy(lWMsg, s.wifiMsg, sizeof(lWMsg) - 1);
        if (s_wifiMsgLbl && s.wifiMsg[0]) lv_label_set_text(s_wifiMsgLbl, s.wifiMsg);
    }
}

void ui_mem_report() {
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    Serial.printf("[MEM] LVGL池 总%u 已用%u%% 空闲%u 碎片%u%% | ESP空闲堆%u\n",
                  (unsigned)m.total_size, (unsigned)m.used_pct,
                  (unsigned)m.free_size, (unsigned)m.frag_pct,
                  (unsigned)ESP.getFreeHeap());
}
