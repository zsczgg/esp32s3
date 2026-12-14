/**
 * 全局状态 v2.0 —— 协议层/网络层（core 0）写，界面（core 1）取快照渲染
 */
#pragma once
#include <stdint.h>
#include "config_store.h"

#define HIST_MAX 6

enum JobResult : uint8_t {
    JR_OK     = 0,  // 已送达电脑 / 云端
    JR_SAVED  = 1,  // 已暂存到本机 Flash
    JR_FAIL   = 2,  // 失败
    JR_DROP   = 3,  // 溢出截断
};

enum Phase : uint8_t {
    PH_IDLE = 0,    // 待机
    PH_RX,          // 接收中
    PH_TX,          // 转发中
    PH_SAVE,        // 暂存中
    PH_RESEND,      // 补发中
    PH_DONE,        // 已完成
    PH_FAIL,        // 失败
};

struct JobRecord {
    uint32_t id;
    uint32_t bytes;
    uint8_t  result;
    uint8_t  hh, mm;        // 0xFF = 未校时
    char     tag[16];
};

struct AppState {
    // 网络
    bool     wifiUp;
    bool     wifiScanning;
    uint8_t  wifiScanVer;
    char     wifiMsg[32];
    char     ip[16];
    char     ssid[33];
    int8_t   rssi;

    // 蓝牙
    bool     bleConn;
    char     devName[20];

    // 输出路由与目标在线状态
    OutputMode outputMode;
    bool       autoFallback;
    bool       pcOnline;
    bool       cloudOnline;

    // 本机 LittleFS 暂存状态
    uint16_t localCount;
    uint32_t localUsedKB;
    uint32_t localTotalKB;
    uint8_t  localListVer;   // 队列变更时递增，UI 据此刷新

    // 当前任务
    Phase    phase;
    uint32_t rxBytes;
    uint32_t jobId;
    uint8_t  percent;
    char     note[40];

    // 今日统计
    uint32_t todayTotal;
    uint32_t todayOk;
    uint32_t todayFail;

    // 历史记录（环形）
    JobRecord hist[HIST_MAX];
    uint8_t   histCount;
    uint8_t   histHead;

    // 北京时间（NTP 校时）
    uint8_t  clockHH;
    uint8_t  clockMM;
    uint32_t uptimeSec;
};

void     state_init();
AppState state_snapshot();

void state_setWifi(bool up, const char* ip, const char* ssid, int rssi);
void state_setWifiScan(bool scanning, bool bumpVer, const char* msg = nullptr);
void state_setBle(bool conn);
void state_setDevName(const char* name);
void state_setOutput(OutputMode mode, bool fallback);
void state_setTargets(bool pcOnline, bool cloudOnline);
void state_setLocalStorage(uint16_t count, uint32_t usedKB, uint32_t totalKB, bool bumpList);

void state_jobBegin(uint32_t jobId, const char* note = nullptr);
void state_jobProgress(uint32_t bytes);
void state_jobPhase(Phase p, const char* note = nullptr);
void state_jobEnd(JobResult r, uint32_t bytes, const char* note = nullptr);

void state_tick();
