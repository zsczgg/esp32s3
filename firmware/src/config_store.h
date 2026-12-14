/**
 * 统一配置存储（NVS 持久化，namespace = "cpb"）
 * 管理 WiFi、蓝牙设备名、输出模式、电脑代理地址、云端服务 URL/Token、离线降级等。
 */
#pragma once
#include <Arduino.h>
#include <stdint.h>

enum OutputMode : uint8_t {
    OUT_PC_PDF      = 0,  // 转发到局域网电脑代理（生成 PDF / 打印）
    OUT_LOCAL_CACHE = 1,  // 暂存到 ESP32 本机 10MB LittleFS（随时补发）
    OUT_CLOUD_SRV   = 2,  // 直推到云端 HTTP 服务器 / 数据库
};

struct SysConfig {
    String     wifiSsid;
    String     wifiPass;
    String     devName;
    OutputMode outputMode;
    bool       autoFallback;   // PC/云端离线或转发失败时，自动降级暂存到本机 Flash
    String     pcHost;
    uint16_t   pcPort;
    String     cloudUrl;       // 例如 http://192.168.8.221:8766/api/print
    String     cloudToken;     // 可选 Bearer Token
    uint8_t    brightness;     // 25~255
    bool       voiceEnabled;   // 语音播报开关
    uint8_t    voiceVol;       // 语音音量 0~100
};

void             cfg_load();
const SysConfig& cfg_get();

void cfg_setWifi(const String& ssid, const String& pass);
void cfg_setDevName(const String& name);
void cfg_setOutputMode(OutputMode mode);
void cfg_setAutoFallback(bool on);
void cfg_setPcAgent(const String& host, uint16_t port);
void cfg_setCloud(const String& url, const String& token);
void cfg_setBrightness(uint8_t val);
void cfg_setVoice(bool enabled, uint8_t vol);

const char* output_mode_name(OutputMode m);
