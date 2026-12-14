/**
 * ============================================================
 *  云打印盒 · ESP32-S3 固件 v2.0.0
 * ============================================================
 *  多输出模式架构：
 *    1) 电脑 PDF（局域网 HTTP 推送至 print_agent.py）
 *    2) 本机暂存（流式写入 ESP32 10MB LittleFS，随时一键补发）
 *    3) 云端入库（推送至云端 HTTP API / SQLite 服务器，支持 Token）
 *    + 离线自动降级暂存、NTP 校时、双核异步零阻塞
 * ============================================================
 */
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <esp_gap_ble_api.h>
#include <freertos/FreeRTOS.h>
#include <esp_wifi.h>
#include <time.h>

#include "config.h"
#include "config_store.h"
#include "job_storage.h"
#include "audio_port.h"
#include "app_state.h"

#if defined(HAS_DISPLAY) && HAS_DISPLAY
  #include "board_profile.h"
  #include "display_port.h"
  #include "ui.h"
  #include <lvgl.h>
  #define UI_ON 1
#else
  #define UI_ON 0
#endif

#define FW_VERSION       "3.0.0"
#define CHUNK_SIZE       4096
#define JOB_HARD_LIMIT   (1024UL * 1024UL)
#define RX_FALLBACK_SIZE 16384
#define RX_PSRAM_SIZE    (256 * 1024)

// ---------------- 环形缓冲（BLE 写，后台 netWorkerTask 读） ----------------
static uint8_t  s_rxFallback[RX_FALLBACK_SIZE];
static uint8_t* s_ring    = s_rxFallback;
static size_t   s_ringCap = RX_FALLBACK_SIZE;
static size_t   s_rHead   = 0;
static size_t   s_rTail   = 0;
static size_t   s_rUsed   = 0;
static uint8_t  s_send[CHUNK_SIZE];
static unsigned long s_lastMs = 0;
static portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;

// ---------------- 当前 BLE 任务状态 ----------------
static volatile bool s_jobActive     = false;
static volatile bool s_forceFlush    = false;
static volatile bool s_manualReconn  = false;
static volatile bool s_wifiScanReq   = false;
static volatile bool s_wifiConnReq   = false;
static char          s_wifiNewSsid[33] = {0};
static char          s_wifiNewPass[65] = {0};
static volatile int  s_resendReq     = -1;   // -1=无, OUT_PC_PDF / OUT_CLOUD_SRV
static volatile int  s_resendOneTgt  = -1;
static char          s_resendOneFile[32] = {0};
static volatile bool s_clearReq      = false;
static char          s_delReqFile[32] = {0};

#if UI_ON
static WifiApInfo    s_scanAps[WIFI_SCAN_MAX];
static int           s_scanCnt = 0;
#endif

static uint32_t      s_jobId         = 0;
static uint16_t      s_chunkSeq      = 0;
static uint32_t      s_rxTotal       = 0;
static uint32_t      s_rxDropped     = 0;
static bool          s_jobHadFail    = false;
static bool          s_jobSavingLoc  = false;  // 本票是否走本机暂存
static OutputMode    s_jobRoute      = OUT_PC_PDF;

// ---------------- 运行统计与网络状态 ----------------
static volatile bool s_bleConn   = false;
static volatile bool s_pcOk      = false;
static volatile bool s_cloudOk   = false;
static volatile bool s_scanning  = false;
static volatile bool s_advOn     = false;
static bool          s_ntpStarted = false;
static uint32_t      s_okJobs = 0, s_failJobs = 0;
static uint32_t      s_okChunks = 0, s_failChunks = 0;
static unsigned long s_ledUntil    = 0;
static unsigned long s_lastWifiTry = 0;
static bool          s_wifiTrying  = false;
static unsigned long s_retryStart  = 0;
static uint8_t       g_apBssid[6]  = {0};
static int           g_apCh        = 0;
static bool          g_apFound     = false;

static BLECharacteristic* s_txCh = nullptr;
static BLECharacteristic* s_ntfChs[8];
static size_t             s_ntfCount = 0;
static volatile bool      s_sendHello = false;
static TaskHandle_t       s_netTaskHandle = nullptr;

static const char* PRESET_NAMES[] = {
  "HM-A300",
  "HM-A300-F616",
  "HM-303Q",
  "XT-423",
  "CC3",
  "BTP-P33",
  "BTP-P39",
  "RPP322N",
  "Printer_58HB",
};
static const int PRESET_COUNT = sizeof(PRESET_NAMES) / sizeof(PRESET_NAMES[0]);

static bool ble_apply_name(const String& rawName);
static void wifiBeginCompat(wifi_auth_mode_t minAuth = WIFI_AUTH_WPA2_PSK);

// ---------------- 环形队列操作 ----------------
static void rxRingInit() {
#if defined(BOARD_HAS_PSRAM)
  if (psramFound()) {
    uint8_t* p = (uint8_t*)ps_malloc(RX_PSRAM_SIZE);
    if (p) {
      s_ring = p; s_ringCap = RX_PSRAM_SIZE;
      Serial.printf("[BUF] PSRAM 环形缓冲: %u KB\n", (unsigned)(s_ringCap / 1024));
      return;
    }
  }
#endif
  s_ring = s_rxFallback; s_ringCap = RX_FALLBACK_SIZE;
  Serial.printf("[BUF] 内部环形缓冲: %u KB\n", (unsigned)(s_ringCap / 1024));
}

static size_t rxRingWriteLocked(const uint8_t* d, size_t n) {
  size_t space = s_ringCap - s_rUsed;
  size_t take = (n < space) ? n : space;
  if (!take) return 0;
  size_t first = s_ringCap - s_rHead;
  if (first >= take) {
    memcpy(s_ring + s_rHead, d, take);
    s_rHead = (s_rHead + take) % s_ringCap;
  } else {
    memcpy(s_ring + s_rHead, d, first);
    memcpy(s_ring, d + first, take - first);
    s_rHead = take - first;
  }
  s_rUsed += take;
  return take;
}

static size_t rxRingReadLocked(uint8_t* out, size_t maxN) {
  size_t take = (s_rUsed < maxN) ? s_rUsed : maxN;
  if (!take) return 0;
  size_t first = s_ringCap - s_rTail;
  if (first >= take) {
    memcpy(out, s_ring + s_rTail, take);
    s_rTail = (s_rTail + take) % s_ringCap;
  } else {
    memcpy(out, s_ring + s_rTail, first);
    memcpy(out + first, s_ring, take - first);
    s_rTail = take - first;
  }
  s_rUsed -= take;
  return take;
}

static size_t rxRingPeekLocked(uint8_t* out, size_t maxN) {
  size_t take = (s_rUsed < maxN) ? s_rUsed : maxN;
  if (!take) return 0;
  size_t first = s_ringCap - s_rTail;
  if (first >= take) memcpy(out, s_ring + s_rTail, take);
  else {
    memcpy(out, s_ring + s_rTail, first);
    memcpy(out + first, s_ring, take - first);
  }
  return take;
}

// ---------------- LED & BLE 通知 ----------------
static inline void ledSet(bool on) {
#if LED_PIN >= 0
  bool lv = LED_ACTIVE_LOW ? !on : on;
  digitalWrite(LED_PIN, lv ? HIGH : LOW);
#else
  (void)on;
#endif
}
static inline void ledPulse(uint16_t ms) {
#if LED_PIN >= 0
  ledSet(true);
  s_ledUntil = millis() + ms;
#else
  (void)ms;
#endif
}

static void ntfSend(const uint8_t* d, size_t n) {
  for (size_t i = 0; i < s_ntfCount; i++) {
    s_ntfChs[i]->setValue((uint8_t*)d, n);
    s_ntfChs[i]->notify();
  }
}

static void syncStorageToState(bool bumpList) {
  StorageStats st = storage_stats();
  state_setLocalStorage(st.jobCount, st.usedKB, st.totalKB, bumpList);
}

// ---------------- 构造目标 URL 与健康探测 URL ----------------
static String buildTargetUrl(OutputMode mode) {
  const SysConfig& c = cfg_get();
  if (mode == OUT_CLOUD_SRV) return c.cloudUrl;
  return String("http://") + c.pcHost + ":" + String((unsigned)c.pcPort) + AGENT_PATH;
}

static String buildHealthUrl(OutputMode mode) {
  const SysConfig& c = cfg_get();
  if (mode == OUT_PC_PDF) {
    return String("http://") + c.pcHost + ":" + String((unsigned)c.pcPort) + "/health";
  }
  // 从 cloudUrl 推导 /health：保留 scheme://host:port
  String u = c.cloudUrl;
  int p = u.indexOf("://");
  int slash = (p >= 0) ? u.indexOf('/', p + 3) : -1;
  String base = (slash >= 0) ? u.substring(0, slash) : u;
  return base + "/health";
}

// ---------------- HTTP 分段推送（通用：支持电脑代理 & 云端 API） ----------------
static bool postChunkTo(OutputMode target, const uint8_t* d, size_t n,
                        uint32_t job, uint16_t seq, bool final) {
  if (WiFi.status() != WL_CONNECTED) return false;

  const SysConfig& c = cfg_get();
  String url = buildTargetUrl(target);

  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(10000);
  if (!http.begin(url)) {
    Serial.printf("[NET] begin 失败: %s\n", url.c_str());
    return false;
  }

  http.addHeader("Content-Type", "application/octet-stream");
  http.addHeader("X-Job-Id", String((unsigned long)job));
  http.addHeader("X-Chunk-Seq", String((unsigned)seq));
  http.addHeader("X-Final", final ? "1" : "0");
  http.addHeader("X-Device", c.devName);
  if (target == OUT_CLOUD_SRV && c.cloudToken.length()) {
    http.addHeader("Authorization", "Bearer " + c.cloudToken);
  }

  int code = http.POST(const_cast<uint8_t*>(d), n);
  if (code > 0) {
    Serial.printf("[NET] (%s) job %lu seg %u %s -> HTTP %d\n",
                  output_mode_name(target), (unsigned long)job, (unsigned)seq,
                  final ? "(final)" : "", code);
  } else {
    Serial.printf("[NET] (%s) job %lu seg %u 失败: %s\n",
                  output_mode_name(target), (unsigned long)job, (unsigned)seq,
                  http.errorToString(code).c_str());
  }
  http.end();

  bool ok = (code >= 200 && code < 300);
  if (target == OUT_PC_PDF) s_pcOk = ok;
  else if (target == OUT_CLOUD_SRV) s_cloudOk = ok;
  state_setTargets(s_pcOk, s_cloudOk);
  return ok;
}

static bool probeOneHealth(OutputMode target) {
  if (WiFi.status() != WL_CONNECTED) return false;
  String url = buildHealthUrl(target);
  HTTPClient http;
  http.setConnectTimeout(1200);
  http.setTimeout(1800);
  bool ok = false;
  if (http.begin(url)) {
    if (target == OUT_CLOUD_SRV && cfg_get().cloudToken.length()) {
      http.addHeader("Authorization", "Bearer " + cfg_get().cloudToken);
    }
    int code = http.GET();
    ok = (code >= 200 && code < 300);
    http.end();
  }
  return ok;
}

static void probeTargetsHealth() {
  bool pc    = probeOneHealth(OUT_PC_PDF);
  bool cloud = probeOneHealth(OUT_CLOUD_SRV);
  if (pc != s_pcOk || cloud != s_cloudOk) {
    Serial.printf("[NET] 健康状态: 电脑=%s  云端=%s\n",
                  pc ? "在线" : "离线", cloud ? "在线" : "离线");
  }
  s_pcOk    = pc;
  s_cloudOk = cloud;
  state_setTargets(pc, cloud);
}

// ---------------- 消费并路由当前 BLE 打印任务的一段 ----------------
static void flushChunk(bool wantFinal) {
  size_t n = 0, remain = 0;
  uint32_t job = 0, totalBytes = 0, droppedBytes = 0;
  uint16_t seq = 0;

  portENTER_CRITICAL(&s_mux);
  job = s_jobId;
  seq = s_chunkSeq;
  n = rxRingReadLocked(s_send, CHUNK_SIZE);
  remain = s_rUsed;
  totalBytes = s_rxTotal;
  droppedBytes = s_rxDropped;
  portEXIT_CRITICAL(&s_mux);

  bool final = wantFinal && (remain == 0);
  if (n == 0 && !final) {
    portENTER_CRITICAL(&s_mux);
    if (s_jobActive && s_rUsed == 0) s_jobActive = false;
    portEXIT_CRITICAL(&s_mux);
    return;
  }

  const SysConfig& c = cfg_get();

  // 第 0 段决定本票的实际输出路由
  if (seq == 0) {
    s_jobRoute = c.outputMode;
    s_jobSavingLoc = false;
    if (s_jobRoute == OUT_LOCAL_CACHE) {
      s_jobSavingLoc = true;
    } else if (WiFi.status() != WL_CONNECTED && c.autoFallback) {
      s_jobSavingLoc = true;
      Serial.println("[ROUTE] WiFi 未连，自动降级暂存到本机 Flash");
    }

    if (s_jobSavingLoc) {
      uint32_t sid = 0;
      if (!storage_job_begin(&sid)) {
        Serial.println("[FS] 打开暂存文件失败");
        s_jobHadFail = true;
      } else {
        state_jobPhase(PH_SAVE, "写入本机 Flash...");
      }
    }
  }

  bool ok = true;
  if (s_jobSavingLoc) {
    state_jobPhase(PH_SAVE, "写入本机 Flash...");
    if (n > 0) ok = storage_job_write(s_send, n);
    if (!ok) s_jobHadFail = true;
  } else {
    state_jobPhase(PH_TX, s_jobRoute == OUT_CLOUD_SRV ? "推送至云端..." : "转发至电脑...");
    ok = postChunkTo(s_jobRoute, s_send, n, job, seq, final);
    ok ? s_okChunks++ : s_failChunks++;
    // 若第 0 段发送失败且开启了离线降级，立刻无缝转存本机，不丢单！
    if (!ok && seq == 0 && c.autoFallback) {
      uint32_t sid = 0;
      if (storage_job_begin(&sid) && storage_job_write(s_send, n)) {
        s_jobSavingLoc = true;
        ok = true;
        Serial.println("[ROUTE] 目标不可达，已无缝降级暂存到本机 Flash");
        state_jobPhase(PH_SAVE, "目标离线，已转存本机");
      } else {
        s_jobHadFail = true;
      }
    } else if (!ok) {
      s_jobHadFail = true;
    }
  }

  portENTER_CRITICAL(&s_mux);
  s_chunkSeq++;
  if (final) s_jobActive = false;
  portEXIT_CRITICAL(&s_mux);

  if (final) {
    if (s_jobSavingLoc) {
      bool saved = storage_job_end(!s_jobHadFail);
      syncStorageToState(true);
      if (saved) {
        s_okJobs++;
        state_jobEnd(JR_SAVED, totalBytes, "已暂存本机");
        audio_play(VOICE_LOCAL_OK);
        Serial.printf("[FS] job %lu 已暂存本机 (%lu B)\n",
                      (unsigned long)job, (unsigned long)totalBytes);
      } else {
        s_failJobs++;
        state_jobEnd(JR_FAIL, totalBytes, "本机写入失败");
        audio_play(VOICE_FAIL);
      }
    } else {
      bool jobOk = !s_jobHadFail && ok;
      if (jobOk) s_okJobs++; else s_failJobs++;
      if (totalBytes > 0) {
        JobResult res = !jobOk ? JR_FAIL : (droppedBytes ? JR_DROP : JR_OK);
        const char* msg = !jobOk ? "推送失败" :
                          (s_jobRoute == OUT_CLOUD_SRV ? "已推送云端" : "已送达电脑");
        state_jobEnd(res, totalBytes, msg);
        if (!jobOk) audio_play(VOICE_FAIL);
        else audio_play(s_jobRoute == OUT_CLOUD_SRV ? VOICE_CLOUD_OK : VOICE_PC_OK);
      }
    }
  }
}

// ---------------- 本机队列一键补发 ----------------
struct ResendCtx {
  OutputMode target;
  uint32_t   jobId;
};

static bool resendChunkCb(const uint8_t* data, size_t len, uint16_t seq, bool isFinal, void* ctx) {
  ResendCtx* r = (ResendCtx*)ctx;
  return postChunkTo(r->target, data, len, r->jobId, seq, isFinal);
}

static void processResendAll(OutputMode target) {
  StoredJob list[STORAGE_LIST_MAX];
  int n = storage_list(list, STORAGE_LIST_MAX);
  if (n <= 0) {
    state_jobPhase(PH_IDLE, "本机队列为空");
    return;
  }
  Serial.printf("[RESEND] 开始补发 %d 票 -> %s\n", n, output_mode_name(target));
  int okCnt = 0;
  // 按从旧到新顺序补发
  for (int i = n - 1; i >= 0; i--) {
    char msg[40];
    snprintf(msg, sizeof(msg), "补发 #%lu -> %s",
             (unsigned long)list[i].id, output_mode_name(target));
    state_jobPhase(PH_RESEND, msg);

    ResendCtx ctx = {target, list[i].id};
    bool ok = storage_stream_job(list[i].filename, CHUNK_SIZE, resendChunkCb, &ctx);
    if (ok) {
      storage_delete(list[i].filename);
      okCnt++;
      syncStorageToState(true);
    } else {
      Serial.printf("[RESEND] #%lu 补发失败，中止后续\n", (unsigned long)list[i].id);
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  char doneMsg[40];
  snprintf(doneMsg, sizeof(doneMsg), "补发完成 %d/%d 票", okCnt, n);
  state_jobPhase(okCnt == n ? PH_DONE : PH_FAIL, doneMsg);
  audio_play(okCnt == n ? VOICE_RESEND_OK : VOICE_FAIL);
  Serial.printf("[RESEND] %s\n", doneMsg);
}

// ---------------- BLE 回调 ----------------
static void onBleData(const uint8_t* d, size_t n) {
  if (!n) return;
  bool overflow = false, newJob = false;
  uint32_t curTotal = 0, curJob = 0;

  portENTER_CRITICAL(&s_mux);
  if (!s_jobActive) {
    s_jobActive  = true;
    s_jobId++;
    s_chunkSeq   = 0;
    s_rxTotal    = 0;
    s_rxDropped  = 0;
    s_jobHadFail = false;
    newJob       = true;
  }
  size_t take = rxRingWriteLocked(d, n);
  s_lastMs = millis();
  s_rxTotal += n;
  if (take < n) { s_rxDropped += (uint32_t)(n - take); overflow = true; }
  curTotal = s_rxTotal;
  curJob   = s_jobId;
  portEXIT_CRITICAL(&s_mux);

  if (newJob) {
    state_jobBegin(curJob, "接收打印数据...");
    audio_play(VOICE_NEW_JOB);
  }
  state_jobProgress(curTotal);
  if (overflow) Serial.printf("[WARN] 环形缓冲满，丢弃 %u B\n", (unsigned)(n - take));
  ledPulse(20);
}

static bool autoReplyStatus(const uint8_t* d, size_t n, const char* src) {
  if (n == 0 || n > 8) return false;
  if (n >= 2 && d[0] == 0x10 && d[1] == 0x04) {
    uint8_t st = 0x16;
    Serial.printf("[TX] 回应 DLE EOT -> %02X (%s)\n", st, src);
    ntfSend(&st, 1);
    return true;
  }
  if (n >= 3 && d[0] == 0x1D && d[1] == 0x72) {
    uint8_t st = 0x16;
    Serial.printf("[TX] 回应 GS r -> %02X (%s)\n", st, src);
    ntfSend(&st, 1);
    return true;
  }
  return false;
}

class RxCallback : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    auto v = c->getValue();
    if (v.empty()) return;
    if (autoReplyStatus((const uint8_t*)v.data(), v.size(), c->getUUID().toString().c_str())) return;
    onBleData((const uint8_t*)v.data(), v.size());
  }
};

class SrvCallback : public BLEServerCallbacks {
  void onConnect(BLEServer* s) override {
    (void)s;
    s_bleConn = true;
    s_sendHello = true;
    state_setBle(true);
    audio_play(VOICE_BLE_CONN);
    Serial.println("\n[BLE] 手机已连接");
    ledSet(true);
  }
  void onDisconnect(BLEServer* s) override {
    (void)s;
    s_bleConn = false;
    state_setBle(false);
    audio_play(VOICE_BLE_DISC);
    Serial.println("\n[BLE] 连接断开，重新广播");
    if (s_jobActive) s_forceFlush = true;
    ledSet(false);
    BLEDevice::startAdvertising();
  }
};

static BLECharacteristic* addPrinterService(BLEServer* srv, const char* svcUuid,
                                            const char* wrUuid, const char* ntfUuid,
                                            const char* label) {
  BLEService* svc = srv->createService(svcUuid);
  if (!svc) return nullptr;
  const bool same = (ntfUuid && strcmp(wrUuid, ntfUuid) == 0);
  uint32_t wrProps = BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR;
  bool wrIsNtf = (!ntfUuid || same);
  if (wrIsNtf) wrProps |= BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ;

  BLECharacteristic* wr = svc->createCharacteristic(wrUuid, wrProps);
  wr->setCallbacks(new RxCallback());
  BLECharacteristic* ntfRet = nullptr;
  if (wrIsNtf) {
    wr->addDescriptor(new BLE2902());
    if (s_ntfCount < 8) s_ntfChs[s_ntfCount++] = wr;
    ntfRet = wr;
  }
  if (ntfUuid && !same) {
    BLECharacteristic* nt = svc->createCharacteristic(
        ntfUuid, BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ |
                 BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    nt->setCallbacks(new RxCallback());
    nt->addDescriptor(new BLE2902());
    if (s_ntfCount < 8) s_ntfChs[s_ntfCount++] = nt;
    ntfRet = nt;
  }
  svc->start();
  Serial.printf("[BLE] 服务 %-5s 就绪\n", label);
  return ntfRet;
}

// ---------------- BLE 改名（不重启，避开库 UAF 缺陷） ----------------
static bool ble_apply_name(const String& rawName) {
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  if (!adv) return false;
  String name = rawName;
  if (name.length() > 20) name = name.substring(0, 20);
  adv->stop();
  delay(80);
  esp_ble_gap_set_device_name(name.c_str());
  delay(40);
  adv->start();
  Serial.printf("[BLE] 广播名 -> \"%s\"\n", name.c_str());
  return true;
}

// ---------------- WiFi 连接（WPA2/WPA3 过渡模式兼容） ----------------
static void wifiBeginCompat(wifi_auth_mode_t minAuth) {
  const SysConfig& cfg = cfg_get();
  wifi_config_t c = {};
  strncpy((char*)c.sta.ssid,     cfg.wifiSsid.c_str(), sizeof(c.sta.ssid) - 1);
  strncpy((char*)c.sta.password, cfg.wifiPass.c_str(), sizeof(c.sta.password) - 1);
  c.sta.scan_method        = WIFI_FAST_SCAN;
  c.sta.sort_method        = WIFI_CONNECT_AP_BY_SIGNAL;
  c.sta.threshold.rssi     = -127;
  c.sta.threshold.authmode = minAuth;
  c.sta.pmf_cfg.capable    = true;
  c.sta.pmf_cfg.required   = false;
  c.sta.sae_pwe_h2e        = WPA3_SAE_PWE_BOTH;
  if (g_apFound) {
    c.sta.bssid_set = 1;
    memcpy(c.sta.bssid, g_apBssid, 6);
    c.sta.channel = g_apCh;
  }
  esp_wifi_disconnect();
  delay(150);
  esp_wifi_set_config(WIFI_IF_STA, &c);
  delay(100);
  esp_wifi_connect();
}

static bool wifiConnectDirected(wifi_auth_mode_t minAuth, unsigned long timeoutMs) {
  wifiBeginCompat(minAuth);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) {
    delay(250);
    ledSet((millis() / 150) % 2);
  }
  return (WiFi.status() == WL_CONNECTED);
}

// ---------------- UI 回调实现（全部非阻塞） ----------------
void app_random_devname() {
  char buf[20];
  snprintf(buf, sizeof(buf), "xiaozhu_%03u", (unsigned)(esp_random() % 1000));
  String nxt(buf);
  cfg_setDevName(nxt);
  state_setDevName(nxt.c_str());
  ble_apply_name(nxt);
}

void app_reconnect_wifi() {
  Serial.println("[UI] 手动重连 WiFi");
  s_manualReconn = true;
}

void app_wifi_scan_start() {
  if (!s_wifiScanReq && !s_scanning) {
    s_wifiScanReq = true;
    state_setWifiScan(true, false, "正在扫描 2.4G WiFi...");
  }
}

void app_wifi_connect(const char* ssid, const char* pass) {
  if (!ssid || !ssid[0]) return;
  portENTER_CRITICAL(&s_mux);
  strncpy(s_wifiNewSsid, ssid, sizeof(s_wifiNewSsid) - 1);
  s_wifiNewSsid[sizeof(s_wifiNewSsid) - 1] = 0;
  strncpy(s_wifiNewPass, pass ? pass : "", sizeof(s_wifiNewPass) - 1);
  s_wifiNewPass[sizeof(s_wifiNewPass) - 1] = 0;
  s_wifiConnReq = true;
  portEXIT_CRITICAL(&s_mux);
  state_setWifiScan(true, false, "正在连接 WiFi...");
}

#if UI_ON
int app_wifi_get_scan(WifiApInfo* out, int maxN) {
  if (!out || maxN <= 0) return 0;
  int n = 0;
  portENTER_CRITICAL(&s_mux);
  n = (s_scanCnt < maxN) ? s_scanCnt : maxN;
  for (int i = 0; i < n; i++) out[i] = s_scanAps[i];
  portEXIT_CRITICAL(&s_mux);
  return n;
}
#endif

void app_reboot() {
  Serial.println("[UI] 重启");
#if UI_ON
  lv_refr_now(nullptr);
#endif
  delay(300);
  ESP.restart();
}

void app_set_output_mode(OutputMode m) {
  cfg_setOutputMode(m);
  state_setOutput(m, cfg_get().autoFallback);
  audio_play(VOICE_BEEP_OK);
  Serial.printf("[UI] 输出模式 -> %s\n", output_mode_name(m));
}

void app_set_auto_fallback(bool on) {
  cfg_setAutoFallback(on);
  state_setOutput(cfg_get().outputMode, on);
  Serial.printf("[UI] 离线自动暂存 -> %s\n", on ? "开" : "关");
}

void app_set_brightness(uint8_t v) {
  cfg_setBrightness(v);
#if UI_ON
  display_setBrightness(v);
#endif
}

void app_set_voice(bool on, uint8_t vol) {
  cfg_setVoice(on, vol);
  audio_set_enabled(on);
  audio_set_volume(vol);
}

void app_voice_test() {
  audio_play(VOICE_TEST);
}

void app_trigger_resend(OutputMode target) {
  if (s_resendReq < 0) s_resendReq = (int)target;
}

void app_resend_one_job(const char* filename, OutputMode target) {
  if (!filename || !filename[0] || s_resendOneTgt >= 0) return;
  strncpy(s_resendOneFile, filename, sizeof(s_resendOneFile) - 1);
  s_resendOneFile[sizeof(s_resendOneFile) - 1] = 0;
  s_resendOneTgt = (int)target;
}

void app_delete_local_job(const char* filename) {
  if (!filename || !filename[0]) return;
  strncpy(s_delReqFile, filename, sizeof(s_delReqFile) - 1);
  s_delReqFile[sizeof(s_delReqFile) - 1] = 0;
}

void app_clear_local_jobs() {
  s_clearReq = true;
}

String app_pc_addr_str() {
  return cfg_get().pcHost + ":" + String((unsigned)cfg_get().pcPort);
}

String app_cloud_host_str() {
  String u = cfg_get().cloudUrl;
  int p = u.indexOf("://");
  if (p >= 0) u = u.substring(p + 3);
  if (u.length() > 22) u = u.substring(0, 22) + "..";
  return u;
}

// ---------------- 串口命令 ----------------
static const int LED_CANDIDATES[] = {42, 48, 38, 47, 21, 14};
static const int LED_CAND_N = sizeof(LED_CANDIDATES) / sizeof(LED_CANDIDATES[0]);

static void handleSerial() {
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (!cmd.length()) return;
  const SysConfig& c = cfg_get();

  if (cmd == "status") {
    size_t used;
    portENTER_CRITICAL(&s_mux); used = s_rUsed; portEXIT_CRITICAL(&s_mux);
    StorageStats fs = storage_stats();
    Serial.printf("固件     : v%s\n", FW_VERSION);
    Serial.printf("设备名   : %s\n", c.devName.c_str());
    Serial.printf("输出模式 : %s  (离线自动暂存=%s)\n",
                  output_mode_name(c.outputMode), c.autoFallback ? "开" : "关");
    Serial.printf("WiFi     : %s  IP=%s  RSSI=%d  (SSID=%s)\n",
                  WiFi.status() == WL_CONNECTED ? "已连接" : "未连接",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI(), c.wifiSsid.c_str());
    Serial.printf("BLE      : %s\n", s_bleConn ? "已连接" : "广播中");
    Serial.printf("电脑代理 : http://%s:%u%s  (%s)\n",
                  c.pcHost.c_str(), (unsigned)c.pcPort, AGENT_PATH, s_pcOk ? "在线" : "离线");
    Serial.printf("云端服务 : %s  (%s)\n", c.cloudUrl.c_str(), s_cloudOk ? "在线" : "离线");
    Serial.printf("本机暂存 : %u 票  (%u / %u KB)\n",
                  (unsigned)fs.jobCount, (unsigned)fs.usedKB, (unsigned)fs.totalKB);
    Serial.printf("任务统计 : 成功 %lu / 失败 %lu   缓冲 %u / %u\n",
                  (unsigned long)s_okJobs, (unsigned long)s_failJobs,
                  (unsigned)used, (unsigned)s_ringCap);
    Serial.printf("系统     : 重启reason=%d  空闲堆=%u  net_tx余栈=%u\n",
                  (int)esp_reset_reason(), (unsigned)ESP.getFreeHeap(),
                  s_netTaskHandle ? (unsigned)uxTaskGetStackHighWaterMark(s_netTaskHandle) : 0);
  } else if (cmd.startsWith("mode ")) {
    String m = cmd.substring(5); m.trim();
    if (m == "pc" || m == "0")         app_set_output_mode(OUT_PC_PDF);
    else if (m == "local" || m == "1") app_set_output_mode(OUT_LOCAL_CACHE);
    else if (m == "cloud" || m == "2") app_set_output_mode(OUT_CLOUD_SRV);
    else Serial.println("用法: mode pc | local | cloud");
  } else if (cmd.startsWith("agent ")) {
    String rest = cmd.substring(6); rest.trim();
    int sp = rest.indexOf(' ');
    String host = (sp < 0) ? rest : rest.substring(0, sp);
    uint16_t port = (sp < 0) ? c.pcPort : (uint16_t)rest.substring(sp + 1).toInt();
    host.trim();
    if (host.length() && port > 0) {
      cfg_setPcAgent(host, port);
      Serial.printf("电脑代理已设为 %s:%u\n", host.c_str(), (unsigned)port);
    }
  } else if (cmd.startsWith("cloud ")) {
    String rest = cmd.substring(6); rest.trim();
    int sp = rest.indexOf(' ');
    String url = (sp < 0) ? rest : rest.substring(0, sp);
    String tok = (sp < 0) ? "" : rest.substring(sp + 1);
    url.trim(); tok.trim();
    if (url.length()) {
      cfg_setCloud(url, tok);
      Serial.printf("云端服务已设为 %s (Token=%s)\n", url.c_str(), tok.length() ? "已设" : "无");
    }
  } else if (cmd == "jobs") {
    StoredJob list[STORAGE_LIST_MAX];
    int n = storage_list(list, STORAGE_LIST_MAX);
    Serial.printf("本机暂存 %d 票:\n", n);
    for (int i = 0; i < n; i++) {
      Serial.printf("  #%lu  %s  %.1f KB\n",
                    (unsigned long)list[i].id, list[i].filename, list[i].bytes / 1024.0);
    }
  } else if (cmd == "resend pc") {
    app_trigger_resend(OUT_PC_PDF);
  } else if (cmd == "resend cloud") {
    app_trigger_resend(OUT_CLOUD_SRV);
  } else if (cmd == "clearjobs") {
    app_clear_local_jobs();
  } else if (cmd.startsWith("wifi ")) {
    int sp = cmd.indexOf(' ', 5);
    if (sp > 5) {
      String s = cmd.substring(5, sp); s.trim();
      String w = cmd.substring(sp + 1); w.trim();
      cfg_setWifi(s, w);
      Serial.println("已保存 WiFi，重启生效...");
      delay(400); ESP.restart();
    }
  } else if (cmd == "names") {
    for (int i = 0; i < PRESET_COUNT; i++) Serial.printf("  %d) %s\n", i + 1, PRESET_NAMES[i]);
  } else if (cmd.startsWith("name ")) {
    String v = cmd.substring(5); v.trim();
    if (v.length()) {
      cfg_setDevName(v);
      state_setDevName(v.c_str());
      ble_apply_name(v);
    }
  } else if (cmd == "ledsweep") {
    for (int i = 0; i < LED_CAND_N; i++) {
      int p = LED_CANDIDATES[i];
      Serial.printf("[LED] 试 GPIO%d\n", p);
      neopixelWrite((uint8_t)p, 40, 0, 0); delay(300);
      neopixelWrite((uint8_t)p, 0, 40, 0); delay(300);
      neopixelWrite((uint8_t)p, 0, 0, 40); delay(300);
      neopixelWrite((uint8_t)p, 0, 0, 0);
    }
#if UI_ON
  } else if (cmd == "mem") { ui_mem_report();
  } else if (cmd == "colortest") { ui_show_color_page();
  } else if (cmd == "perf") { display_perf_report();
  } else if (cmd == "perfreset") { display_perf_reset();
  } else if (cmd == "tpminmax") { display_touch_range_report();
  } else if (cmd == "tpminmaxreset") { display_touch_range_reset();
  } else if (cmd.startsWith("tpcal")) {
    String arg = cmd.substring(5); arg.trim();
    if (!arg.length()) display_touch_cal_report();
    else if (arg == "auto") display_touch_cal_auto();
    else if (arg == "reset") display_touch_cal_reset();
    else {
      int x0, x1, y0, y1;
      if (sscanf(arg.c_str(), "%d %d %d %d", &x0, &x1, &y0, &y1) == 4)
        display_touch_cal_set(x0, x1, y0, y1);
    }
  } else if (cmd.startsWith("tprot")) {
    touch_set_rotation(cmd.substring(5).toInt());
  } else if (cmd == "i2cscan") { i2c_scan(PIN_TP_SDA, PIN_TP_SCL);
  } else if (cmd == "lcdinfo") {
    Serial.printf("屏: %dx%d 旋转=%d init=%s\n", SCREEN_W, SCREEN_H, LCD_ROTATION, display_ok() ? "OK" : "FAIL");
#endif
  } else if (cmd == "beep") {
    audio_beep_test();
  } else if (cmd.startsWith("vol ")) {
    int v = cmd.substring(4).toInt();
    app_set_voice(cfg_get().voiceEnabled, (uint8_t)constrain(v, 0, 100));
    Serial.printf("[AUDIO] 音量 -> %d%%\n", (int)audio_get_volume());
  } else if (cmd.startsWith("say ")) {
    int id = cmd.substring(4).toInt();
    audio_play((VoiceId)id);
    Serial.printf("[AUDIO] 播报 #%d\n", id);
  } else if (cmd == "reboot") {
    ESP.restart();
  } else {
    Serial.println("命令: status | mode pc|local|cloud | agent <IP> [端口] | cloud <URL> [token] | jobs | resend pc|cloud | clearjobs | name <名> | tpcal [auto|reset] | mem | perf | colortest | reboot");
  }
}

static void doWifiScanAsync() {
  s_scanning = true;
  if (s_advOn) {
    BLEAdvertising* adv = BLEDevice::getAdvertising();
    if (adv) adv->stop();
    s_advOn = false;
  }
  delay(150);
  int n = WiFi.scanNetworks(false, false);
  Serial.printf("[WiFi] 扫描发现 %d 个网络\n", n);
#if UI_ON
  WifiApInfo tmp[WIFI_SCAN_MAX];
  int cnt = 0;
  for (int i = 0; i < n && cnt < WIFI_SCAN_MAX; i++) {
    String ss = WiFi.SSID(i);
    if (!ss.length()) continue;
    bool dup = false;
    for (int k = 0; k < cnt; k++) {
      if (ss == tmp[k].ssid) { dup = true; break; }
    }
    if (dup) continue;
    strncpy(tmp[cnt].ssid, ss.c_str(), sizeof(tmp[cnt].ssid) - 1);
    tmp[cnt].ssid[sizeof(tmp[cnt].ssid) - 1] = 0;
    tmp[cnt].rssi    = (int8_t)WiFi.RSSI(i);
    tmp[cnt].secured = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    cnt++;
  }
  portENTER_CRITICAL(&s_mux);
  s_scanCnt = cnt;
  for (int i = 0; i < cnt; i++) s_scanAps[i] = tmp[i];
  portEXIT_CRITICAL(&s_mux);
#endif
  WiFi.scanDelete();
  s_scanning = false;
  if (!s_advOn) {
    BLEAdvertising* adv = BLEDevice::getAdvertising();
    if (adv) adv->start();
    s_advOn = true;
  }
  char msg[32];
  snprintf(msg, sizeof(msg), "找到 %d 个 2.4G 网络", n > 0 ? n : 0);
  state_setWifiScan(false, true, msg);
}

static void doWifiConnectNew() {
  char ssid[33], pass[65];
  portENTER_CRITICAL(&s_mux);
  strncpy(ssid, s_wifiNewSsid, sizeof(ssid));
  strncpy(pass, s_wifiNewPass, sizeof(pass));
  s_wifiConnReq = false;
  portEXIT_CRITICAL(&s_mux);

  s_scanning = true;
  if (s_advOn) {
    BLEAdvertising* adv = BLEDevice::getAdvertising();
    if (adv) adv->stop();
    s_advOn = false;
  }
  cfg_setWifi(String(ssid), String(pass));
  g_apFound = false;
  Serial.printf("[WiFi] 切换到新网络: %s\n", ssid);
  bool ok = wifiConnectDirected(WIFI_AUTH_WPA2_PSK, 7000) ||
            wifiConnectDirected(WIFI_AUTH_WPA2_WPA3_PSK, 6000) ||
            wifiConnectDirected(WIFI_AUTH_OPEN, 5000);
  s_scanning = false;
  if (!s_advOn) {
    BLEAdvertising* adv = BLEDevice::getAdvertising();
    if (adv) adv->start();
    s_advOn = true;
  }
  state_setWifiScan(false, false, ok ? "连接成功!" : "连接失败，请查密码");
  audio_play(ok ? VOICE_WIFI_OK : VOICE_FAIL);
  Serial.printf("[WiFi] 切换结果: %s\n", ok ? "成功" : "失败");
}

// ---------------- 后台网络与存储任务（core 0） ----------------
static void netWorkerTask(void* arg) {
  (void)arg;
  unsigned long lastHealthMs = 0;

  for (;;) {
    unsigned long now = millis();

    // 0) 屏幕端 WiFi 扫描 / 切换连接请求
    if (s_wifiScanReq && !s_jobActive) {
      s_wifiScanReq = false;
      doWifiScanAsync();
      continue;
    }
    if (s_wifiConnReq && !s_jobActive) {
      doWifiConnectNew();
      continue;
    }

    // 1) 手动重连 WiFi
    if (s_manualReconn) {
      s_manualReconn = false;
      s_wifiTrying   = true;
      s_retryStart   = now;
      s_lastWifiTry  = now;
      if (s_advOn) {
        BLEAdvertising* adv = BLEDevice::getAdvertising();
        if (adv) adv->stop();
        s_advOn = false;
      }
      wifiBeginCompat(WIFI_AUTH_WPA2_PSK);
    }

    // 2) WiFi 断线自动重连 + 首次连上启动 NTP 北京时间校时
    if (!s_scanning) {
      if (WiFi.status() == WL_CONNECTED) {
        if (!s_ntpStarted) {
          configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org");
          s_ntpStarted = true;
        }
        if (!s_advOn) {
          BLEAdvertising* adv = BLEDevice::getAdvertising();
          if (adv) adv->start();
          s_advOn = true;
        }
        s_wifiTrying = false;
      } else if (!s_wifiTrying) {
        if (now - s_lastWifiTry > 10000) {
          s_wifiTrying  = true;
          s_retryStart  = now;
          s_lastWifiTry = now;
          if (s_advOn) {
            BLEAdvertising* adv = BLEDevice::getAdvertising();
            if (adv) adv->stop();
            s_advOn = false;
          }
          wifiBeginCompat(WIFI_AUTH_WPA2_PSK);
        } else if (!s_advOn) {
          BLEAdvertising* adv = BLEDevice::getAdvertising();
          if (adv) adv->start();
          s_advOn = true;
        }
      } else if (now - s_retryStart > 12000) {
        s_wifiTrying = false;
        if (!s_advOn) {
          BLEAdvertising* adv = BLEDevice::getAdvertising();
          if (adv) adv->start();
          s_advOn = true;
        }
      }
    }

    // 3) 消费 BLE 环形缓冲
    bool force = false;
    if (s_forceFlush) { s_forceFlush = false; force = true; }

    size_t used = 0;
    unsigned long last = 0;
    uint32_t total = 0;
    bool active = false;
    portENTER_CRITICAL(&s_mux);
    used = s_rUsed; last = s_lastMs; total = s_rxTotal; active = s_jobActive;
    portEXIT_CRITICAL(&s_mux);

    if (active) {
      unsigned long nowCheck = millis();
      bool hitLimit = (total >= JOB_HARD_LIMIT);
      bool idle     = ((long)(nowCheck - last) > (long)JOB_IDLE_MS);
      if (force || hitLimit) {
        while (true) {
          flushChunk(true);
          portENTER_CRITICAL(&s_mux);
          bool still = s_jobActive;
          portEXIT_CRITICAL(&s_mux);
          if (!still) break;
          vTaskDelay(pdMS_TO_TICKS(2));
        }
      } else if (used >= CHUNK_SIZE) {
        flushChunk(false);
        continue;
      } else if (idle) {
        flushChunk(true);
      }
    } else {
      // 4) 空闲时处理 UI/串口发来的队列管理请求
      if (s_delReqFile[0]) {
        char fname[32];
        strncpy(fname, s_delReqFile, sizeof(fname));
        s_delReqFile[0] = 0;
        storage_delete(fname);
        syncStorageToState(true);
      }
      if (s_clearReq) {
        s_clearReq = false;
        int rm = storage_clear_all();
        syncStorageToState(true);
        Serial.printf("[FS] 已清空本机暂存 (%d 票)\n", rm);
      }
      if (s_resendOneTgt >= 0 && s_resendOneFile[0]) {
        OutputMode tgt = (OutputMode)s_resendOneTgt;
        char fname[32];
        strncpy(fname, s_resendOneFile, sizeof(fname));
        s_resendOneTgt = -1;
        s_resendOneFile[0] = 0;
        uint32_t jid = (uint32_t)strtoul(fname + 2, nullptr, 10);
        state_jobPhase(PH_RESEND, "补发单条任务...");
        ResendCtx ctx = {tgt, jid ? jid : 1};
        bool ok = storage_stream_job(fname, CHUNK_SIZE, resendChunkCb, &ctx);
        if (ok) {
          storage_delete(fname);
          syncStorageToState(true);
          state_jobPhase(PH_DONE, "单条补发成功");
        } else {
          state_jobPhase(PH_FAIL, "补发失败，检查目标在线");
        }
      }
      if (s_resendReq >= 0) {
        OutputMode tgt = (OutputMode)s_resendReq;
        s_resendReq = -1;
        processResendAll(tgt);
      }
      // 5) 每 15 秒探测电脑代理 & 云端服务健康状态
      if (!s_scanning && (lastHealthMs == 0 || now - lastHealthMs > 15000)) {
        lastHealthMs = now;
        probeTargetsHealth();
      }
    }

    vTaskDelay(pdMS_TO_TICKS(15));
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\n\n=== 云打印盒 v%s ===\n", FW_VERSION);

  state_init();
  cfg_load();
  storage_init();
  rxRingInit();

  const SysConfig& c = cfg_get();
  state_setDevName(c.devName.c_str());
  state_setOutput(c.outputMode, c.autoFallback);
  syncStorageToState(true);

#if UI_ON
  if (display_init()) {
    display_setBrightness(c.brightness);
    display_lvgl_init();
    ui_init();
    Serial.println("[UI] LVGL v3 卡通界面已启动");
  }
#endif

  // 初始化 ES8311 + FM8002E 语音引擎（在 display_init 之后，与触摸共用 I2C）
  audio_set_enabled(c.voiceEnabled);
  audio_set_volume(c.voiceVol);
  audio_init();

#if LED_PIN >= 0
  pinMode(LED_PIN, OUTPUT);
  ledSet(false);
#endif

  // 先起 BLE（共存要求）
  BLEDevice::init(c.devName.c_str());
  BLEServer* srv = BLEDevice::createServer();
  srv->setCallbacks(new SrvCallback());
  addPrinterService(srv, SVC_FF00, CHR_FF02, CHR_FF01, "FF00");
  addPrinterService(srv, SVC_18F0, CHR_2AF0, CHR_2AF1, "18F0");
  addPrinterService(srv, SVC_FFE0, CHR_FFE1, CHR_FFE1, "FFE0");
  s_txCh = addPrinterService(srv, SVC_NUS, CHR_NUS_RX, CHR_NUS_TX, "NUS");

  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->setScanResponse(false);
  adv->setMinPreferred(0x06);

  // 再起 WiFi
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true, false);
  delay(200);
  {
    int n = WiFi.scanNetworks(false, true);
    for (int i = 0; i < n; i++) {
      if (WiFi.SSID(i) == c.wifiSsid) {
        g_apCh = WiFi.channel(i);
        memcpy(g_apBssid, WiFi.BSSID(i), 6);
        g_apFound = true;
        break;
      }
    }
    WiFi.scanDelete();
  }
  if (!wifiConnectDirected(WIFI_AUTH_WPA2_PSK,      8000) &&
      !wifiConnectDirected(WIFI_AUTH_WPA2_WPA3_PSK, 7000) &&
      !wifiConnectDirected(WIFI_AUTH_WPA3_PSK,      7000)) {
    Serial.println("[NET] WiFi 暂未连上，开启 BLE 广播并支持本机暂存");
  } else {
    Serial.printf("[NET] 已连接 IP=%s RSSI=%d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
  }

  BLEDevice::startAdvertising();
  s_advOn = true;
  audio_play(VOICE_READY);
  Serial.printf("[BLE] 广播中: \"%s\" (空闲堆 %u)\n",
                c.devName.c_str(), (unsigned)ESP.getFreeHeap());

#if CONFIG_FREERTOS_UNICORE
  xTaskCreate(netWorkerTask, "net_tx", 8192, nullptr, 1, &s_netTaskHandle);
#else
  xTaskCreatePinnedToCore(netWorkerTask, "net_tx", 8192, nullptr, 1, &s_netTaskHandle, 0);
#endif
}

void loop() {
  unsigned long now = millis();

  if (s_ledUntil && now > s_ledUntil) { ledSet(s_bleConn); s_ledUntil = 0; }

  static unsigned long helloAt = 0;
  if (s_sendHello) {
    if (!helloAt) helloAt = now + 1200;
    if (now >= helloAt) {
      uint8_t st = 0x16;
      ntfSend(&st, 1);
      s_sendHello = false;
      helloAt = 0;
    }
  }

  if (Serial.available()) handleSerial();

  static unsigned long lastTick = 0;
  if (now - lastTick > 1000) {
    lastTick = now;
    state_tick();
    bool up = (WiFi.status() == WL_CONNECTED);
    String ip = up ? WiFi.localIP().toString() : String("");
    state_setWifi(up, ip.c_str(), cfg_get().wifiSsid.c_str(), up ? WiFi.RSSI() : 0);
  }

#if UI_ON
  display_task();
  ui_update();
#endif

  delay(5);
}
