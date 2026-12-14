#include "config_store.h"
#include "config.h"
#include <Preferences.h>

static SysConfig s_cfg;

void cfg_load() {
    Preferences p;
    p.begin("cpb", true);
    s_cfg.wifiSsid     = p.getString("ssid", WIFI_SSID);
    s_cfg.wifiPass     = p.getString("pass", WIFI_PASS);
    s_cfg.devName      = p.getString("name", DEV_NAME);
    uint8_t om         = p.getUChar("out_mode", (uint8_t)OUT_PC_PDF);
    s_cfg.outputMode   = (om <= OUT_CLOUD_SRV) ? (OutputMode)om : OUT_PC_PDF;
    s_cfg.autoFallback = p.getBool("fallback", true);
    s_cfg.pcHost       = p.getString("ag_host", AGENT_HOST);
    s_cfg.pcPort       = p.getUShort("ag_port", AGENT_PORT);
    // 默认云端地址指向同机 8766 端口的轻量服务端，串口 cloud <url> [token] 可随时改
    String defaultCloud = String("http://") + s_cfg.pcHost + ":8766/api/print";
    s_cfg.cloudUrl     = p.getString("cld_url", defaultCloud);
    s_cfg.cloudToken   = p.getString("cld_tok", "");
    s_cfg.brightness   = p.getUChar("bright", 200);
    s_cfg.voiceEnabled = p.getBool("voice_on", true);
    s_cfg.voiceVol     = p.getUChar("voice_vol", 70);
    p.end();

    if (!s_cfg.devName.length() || !s_cfg.devName.startsWith("xiaozhu_")) {
        char rnd[20];
        snprintf(rnd, sizeof(rnd), "xiaozhu_%03u", (unsigned)(esp_random() % 1000));
        s_cfg.devName = rnd;
        Preferences pw;
        pw.begin("cpb", false);
        pw.putString("name", s_cfg.devName);
        pw.end();
    }
    if (!s_cfg.pcHost.length())   s_cfg.pcHost  = AGENT_HOST;
    if (s_cfg.pcPort == 0)        s_cfg.pcPort  = AGENT_PORT;
    if (!s_cfg.cloudUrl.length()) s_cfg.cloudUrl = defaultCloud;
    if (s_cfg.brightness < 25)    s_cfg.brightness = 25;
}

const SysConfig& cfg_get() { return s_cfg; }

void cfg_setWifi(const String& ssid, const String& pass) {
    s_cfg.wifiSsid = ssid;
    s_cfg.wifiPass = pass;
    Preferences p;
    p.begin("cpb", false);
    p.putString("ssid", ssid);
    p.putString("pass", pass);
    p.end();
}

void cfg_setDevName(const String& name) {
    s_cfg.devName = name;
    Preferences p;
    p.begin("cpb", false);
    p.putString("name", name);
    p.end();
}

void cfg_setOutputMode(OutputMode mode) {
    s_cfg.outputMode = mode;
    Preferences p;
    p.begin("cpb", false);
    p.putUChar("out_mode", (uint8_t)mode);
    p.end();
}

void cfg_setAutoFallback(bool on) {
    s_cfg.autoFallback = on;
    Preferences p;
    p.begin("cpb", false);
    p.putBool("fallback", on);
    p.end();
}

void cfg_setPcAgent(const String& host, uint16_t port) {
    s_cfg.pcHost = host;
    s_cfg.pcPort = port;
    Preferences p;
    p.begin("cpb", false);
    p.putString("ag_host", host);
    p.putUShort("ag_port", port);
    p.end();
}

void cfg_setCloud(const String& url, const String& token) {
    s_cfg.cloudUrl   = url;
    s_cfg.cloudToken = token;
    Preferences p;
    p.begin("cpb", false);
    p.putString("cld_url", url);
    p.putString("cld_tok", token);
    p.end();
}

void cfg_setBrightness(uint8_t val) {
    if (val < 25) val = 25;
    s_cfg.brightness = val;
    Preferences p;
    p.begin("cpb", false);
    p.putUChar("bright", val);
    p.end();
}

void cfg_setVoice(bool enabled, uint8_t vol) {
    if (vol > 100) vol = 100;
    s_cfg.voiceEnabled = enabled;
    s_cfg.voiceVol     = vol;
    Preferences p;
    p.begin("cpb", false);
    p.putBool("voice_on", enabled);
    p.putUChar("voice_vol", vol);
    p.end();
}

const char* output_mode_name(OutputMode m) {
    switch (m) {
        case OUT_PC_PDF:      return "电脑PDF";
        case OUT_LOCAL_CACHE: return "本机暂存";
        case OUT_CLOUD_SRV:   return "云端入库";
        default:              return "未知";
    }
}
