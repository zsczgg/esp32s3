/**
 * LVGL 界面 v3.0（极简绘本卡通风 + 全套交互组件 + WiFi 扫描配网）
 */
#pragma once
#include <stdint.h>
#include <Arduino.h>
#include "config_store.h"

#define WIFI_SCAN_MAX 12

struct WifiApInfo {
    char   ssid[33];
    int8_t rssi;
    bool   secured;
};

// 由 main.cpp 实现的非阻塞操作回调
void        app_random_devname();
void        app_reconnect_wifi();
void        app_wifi_scan_start();
void        app_wifi_connect(const char* ssid, const char* pass);
int         app_wifi_get_scan(WifiApInfo* out, int maxN);
void        app_reboot();
void        app_set_output_mode(OutputMode m);
void        app_set_auto_fallback(bool on);
void        app_set_brightness(uint8_t v);
void        app_set_voice(bool on, uint8_t vol);
void        app_voice_test();
void        app_trigger_resend(OutputMode target);
void        app_resend_one_job(const char* filename, OutputMode target);
void        app_delete_local_job(const char* filename);
void        app_clear_local_jobs();
String      app_pc_addr_str();
String      app_cloud_host_str();

void ui_init();
void ui_update();
void ui_show_color_page();
void ui_color_apply(int idx);
void ui_mem_report();
