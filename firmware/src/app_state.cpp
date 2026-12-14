#include "app_state.h"

#include <Arduino.h>
#include <string.h>
#include <time.h>

static AppState     s_st;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t     s_bootMs = 0;
static int          s_lastYday = -1;

static inline void lock()   { portENTER_CRITICAL(&s_mux); }
static inline void unlock() { portEXIT_CRITICAL(&s_mux); }

static void copyStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || !dstSize) return;
    if (!src) { dst[0] = 0; return; }
    strncpy(dst, src, dstSize - 1);
    dst[dstSize - 1] = 0;
}

void state_init() {
    lock();
    memset(&s_st, 0, sizeof(s_st));
    s_st.phase   = PH_IDLE;
    s_st.clockHH = 0xFF;
    s_st.clockMM = 0xFF;
    copyStr(s_st.devName, sizeof(s_st.devName), "HM-A300");
    unlock();
    s_bootMs = millis();
}

AppState state_snapshot() {
    AppState copy;
    lock();
    copy = s_st;
    unlock();
    return copy;
}

void state_setWifi(bool up, const char* ip, const char* ssid, int rssi) {
    lock();
    s_st.wifiUp = up;
    s_st.rssi = (int8_t)rssi;
    if (ip)   copyStr(s_st.ip, sizeof(s_st.ip), ip);
    if (ssid) copyStr(s_st.ssid, sizeof(s_st.ssid), ssid);
    if (!up)  s_st.ip[0] = 0;
    unlock();
}

void state_setWifiScan(bool scanning, bool bumpVer, const char* msg) {
    lock();
    s_st.wifiScanning = scanning;
    if (bumpVer) s_st.wifiScanVer++;
    if (msg) copyStr(s_st.wifiMsg, sizeof(s_st.wifiMsg), msg);
    unlock();
}

void state_setBle(bool conn) {
    lock();
    s_st.bleConn = conn;
    unlock();
}

void state_setDevName(const char* name) {
    if (!name) return;
    lock();
    copyStr(s_st.devName, sizeof(s_st.devName), name);
    unlock();
}

void state_setOutput(OutputMode mode, bool fallback) {
    lock();
    s_st.outputMode   = mode;
    s_st.autoFallback = fallback;
    unlock();
}

void state_setTargets(bool pcOnline, bool cloudOnline) {
    lock();
    s_st.pcOnline    = pcOnline;
    s_st.cloudOnline = cloudOnline;
    unlock();
}

void state_setLocalStorage(uint16_t count, uint32_t usedKB, uint32_t totalKB, bool bumpList) {
    lock();
    s_st.localCount   = count;
    s_st.localUsedKB  = usedKB;
    s_st.localTotalKB = totalKB;
    if (bumpList) s_st.localListVer++;
    unlock();
}

void state_jobBegin(uint32_t jobId, const char* note) {
    lock();
    s_st.jobId   = jobId;
    s_st.rxBytes = 0;
    s_st.percent = 0;
    s_st.phase   = PH_RX;
    if (note) copyStr(s_st.note, sizeof(s_st.note), note);
    else      s_st.note[0] = 0;
    unlock();
}

void state_jobProgress(uint32_t bytes) {
    lock();
    s_st.rxBytes = bytes;
    if (s_st.phase == PH_IDLE) s_st.phase = PH_RX;
    unlock();
}

void state_jobPhase(Phase p, const char* note) {
    lock();
    s_st.phase = p;
    if (note) copyStr(s_st.note, sizeof(s_st.note), note);
    unlock();
}

void state_jobEnd(JobResult r, uint32_t bytes, const char* note) {
    lock();
    JobRecord& rec = s_st.hist[s_st.histHead];
    rec.id     = s_st.jobId;
    rec.bytes  = bytes;
    rec.result = (uint8_t)r;
    rec.hh     = 0xFF;
    rec.mm     = 0xFF;

    time_t now = time(nullptr);
    if (now > 1600000000) {
        struct tm tmv;
        localtime_r(&now, &tmv);
        rec.hh = (uint8_t)tmv.tm_hour;
        rec.mm = (uint8_t)tmv.tm_min;
        s_lastYday = tmv.tm_yday;
    }

    snprintf(rec.tag, sizeof(rec.tag), "#%lu", (unsigned long)rec.id);

    s_st.histHead = (s_st.histHead + 1) % HIST_MAX;
    if (s_st.histCount < HIST_MAX) s_st.histCount++;

    s_st.todayTotal++;
    if (r == JR_OK || r == JR_SAVED) s_st.todayOk++;
    else if (r == JR_FAIL)           s_st.todayFail++;

    s_st.phase   = (r == JR_FAIL) ? PH_FAIL : PH_DONE;
    s_st.rxBytes = bytes;
    s_st.percent = 100;
    if (note) copyStr(s_st.note, sizeof(s_st.note), note);
    unlock();
}

void state_tick() {
    uint32_t up = (millis() - s_bootMs) / 1000;

    int yday = -1;
    uint8_t hh = 0xFF, mm = 0xFF;
    time_t now = time(nullptr);
    if (now > 1600000000) {
        struct tm tmv;
        localtime_r(&now, &tmv);
        yday = tmv.tm_yday;
        hh   = (uint8_t)tmv.tm_hour;
        mm   = (uint8_t)tmv.tm_min;
    }

    lock();
    s_st.uptimeSec = up;
    s_st.clockHH   = hh;
    s_st.clockMM   = mm;
    if (yday >= 0 && s_lastYday >= 0 && yday != s_lastYday) {
        s_st.todayTotal = 0;
        s_st.todayOk    = 0;
        s_st.todayFail  = 0;
    }
    if (yday >= 0) s_lastYday = yday;
    unlock();
}
