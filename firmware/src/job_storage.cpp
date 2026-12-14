#include "job_storage.h"
#include <LittleFS.h>
#include <FS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <algorithm>
#include <vector>

static const char* kJobsDir = "/jobs";
static SemaphoreHandle_t s_fsMtx = nullptr;
static bool     s_mounted  = false;
static uint32_t s_nextId   = 1;
static File     s_curFile;
static String   s_curPath;
static uint32_t s_curWritten = 0;

static void fsLock()   { if (s_fsMtx) xSemaphoreTake(s_fsMtx, portMAX_DELAY); }
static void fsUnlock() { if (s_fsMtx) xSemaphoreGive(s_fsMtx); }

static uint32_t parseJobId(const char* name) {
    // 兼容 "j_000001.bin" 或 "/jobs/j_000001.bin"
    const char* p = strrchr(name, '/');
    p = p ? (p + 1) : name;
    if (strncmp(p, "j_", 2) != 0) return 0;
    return (uint32_t)strtoul(p + 2, nullptr, 10);
}

bool storage_init() {
    if (!s_fsMtx) s_fsMtx = xSemaphoreCreateMutex();
    fsLock();
    // formatOnFail = true：首次换 16MB 分区表时自动格式化 10MB LittleFS
    s_mounted = LittleFS.begin(true, "/littlefs", 8, "spiffs");
    if (!s_mounted) {
        Serial.println("[FS] LittleFS 挂载失败！");
        fsUnlock();
        return false;
    }
    if (!LittleFS.exists(kJobsDir)) {
        LittleFS.mkdir(kJobsDir);
    }

    // 扫描已有文件，确定下一个自增序号
    uint32_t maxId = 0;
    uint16_t cnt = 0;
    File dir = LittleFS.open(kJobsDir);
    if (dir && dir.isDirectory()) {
        File f = dir.openNextFile();
        while (f) {
            if (!f.isDirectory()) {
                uint32_t id = parseJobId(f.name());
                if (id > maxId) maxId = id;
                cnt++;
            }
            f = dir.openNextFile();
        }
        dir.close();
    }
    s_nextId = maxId + 1;
    uint32_t totalKB = LittleFS.totalBytes() / 1024;
    uint32_t usedKB  = LittleFS.usedBytes() / 1024;
    fsUnlock();

    Serial.printf("[FS] LittleFS 就绪: %u / %u KB，已存 %u 票（下个编号 #%lu）\n",
                  (unsigned)usedKB, (unsigned)totalKB, (unsigned)cnt, (unsigned long)s_nextId);
    return true;
}

StorageStats storage_stats() {
    StorageStats st = {false, 0, 0, 0};
    if (!s_mounted) return st;
    fsLock();
    st.mounted = true;
    st.totalKB = LittleFS.totalBytes() / 1024;
    st.usedKB  = LittleFS.usedBytes() / 1024;
    File dir = LittleFS.open(kJobsDir);
    if (dir && dir.isDirectory()) {
        File f = dir.openNextFile();
        while (f) {
            if (!f.isDirectory() && parseJobId(f.name()) > 0) st.jobCount++;
            f = dir.openNextFile();
        }
        dir.close();
    }
    fsUnlock();
    return st;
}

bool storage_job_begin(uint32_t* outId) {
    if (!s_mounted) return false;
    fsLock();
    if (s_curFile) {
        s_curFile.close();
    }
    uint32_t id = s_nextId++;
    char path[48];
    snprintf(path, sizeof(path), "%s/j_%06lu.bin", kJobsDir, (unsigned long)id);
    s_curPath = path;
    s_curFile = LittleFS.open(s_curPath, FILE_WRITE);
    s_curWritten = 0;
    bool ok = (bool)s_curFile;
    if (ok && outId) *outId = id;
    fsUnlock();
    return ok;
}

bool storage_job_write(const uint8_t* data, size_t len) {
    if (!s_mounted || !len) return true;
    fsLock();
    if (!s_curFile) { fsUnlock(); return false; }
    size_t w = s_curFile.write(data, len);
    s_curWritten += w;
    fsUnlock();
    return (w == len);
}

bool storage_job_end(bool commit) {
    if (!s_mounted) return false;
    fsLock();
    if (s_curFile) {
        s_curFile.flush();
        s_curFile.close();
    }
    bool ok = commit && (s_curWritten > 0);
    if (!ok && s_curPath.length()) {
        LittleFS.remove(s_curPath);
    }
    s_curPath = "";
    s_curWritten = 0;
    fsUnlock();
    return ok;
}

int storage_list(StoredJob* out, int maxN) {
    if (!s_mounted || !out || maxN <= 0) return 0;
    std::vector<StoredJob> items;
    fsLock();
    File dir = LittleFS.open(kJobsDir);
    if (dir && dir.isDirectory()) {
        File f = dir.openNextFile();
        while (f) {
            if (!f.isDirectory()) {
                uint32_t id = parseJobId(f.name());
                if (id > 0) {
                    StoredJob j = {};
                    j.id = id;
                    j.bytes = (uint32_t)f.size();
                    const char* base = strrchr(f.name(), '/');
                    base = base ? (base + 1) : f.name();
                    strncpy(j.filename, base, sizeof(j.filename) - 1);
                    items.push_back(j);
                }
            }
            f = dir.openNextFile();
        }
        dir.close();
    }
    fsUnlock();

    std::sort(items.begin(), items.end(), [](const StoredJob& a, const StoredJob& b) {
        return a.id > b.id;  // 最新排最前
    });
    int n = (int)items.size();
    if (n > maxN) n = maxN;
    for (int i = 0; i < n; i++) out[i] = items[i];
    return n;
}

bool storage_delete(const char* filename) {
    if (!s_mounted || !filename || !filename[0]) return false;
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", kJobsDir, filename);
    fsLock();
    bool ok = LittleFS.remove(path);
    fsUnlock();
    return ok;
}

int storage_clear_all() {
    if (!s_mounted) return 0;
    std::vector<String> names;
    fsLock();
    File dir = LittleFS.open(kJobsDir);
    if (dir && dir.isDirectory()) {
        File f = dir.openNextFile();
        while (f) {
            if (!f.isDirectory()) {
                const char* base = strrchr(f.name(), '/');
                base = base ? (base + 1) : f.name();
                names.push_back(String(kJobsDir) + "/" + base);
            }
            f = dir.openNextFile();
        }
        dir.close();
    }
    int removed = 0;
    for (const auto& p : names) {
        if (LittleFS.remove(p)) removed++;
    }
    fsUnlock();
    return removed;
}

bool storage_stream_job(const char* filename, size_t chunkSize, ChunkSenderCb cb, void* ctx) {
    if (!s_mounted || !filename || !cb || chunkSize == 0) return false;
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", kJobsDir, filename);

    uint8_t* buf = (uint8_t*)malloc(chunkSize);
    if (!buf) return false;

    fsLock();
    File f = LittleFS.open(path, FILE_READ);
    if (!f) {
        fsUnlock();
        free(buf);
        return false;
    }
    size_t total = f.size();
    size_t pos = 0;
    uint16_t seq = 0;
    bool allOk = true;

    while (pos < total) {
        size_t toRead = (total - pos < chunkSize) ? (total - pos) : chunkSize;
        size_t n = f.read(buf, toRead);
        if (n == 0) { allOk = false; break; }
        pos += n;
        bool isFinal = (pos >= total);
        // 回调期间释放文件系统锁，避免 HTTP 阻塞其他 FS 读写
        fsUnlock();
        bool sent = cb(buf, n, seq++, isFinal, ctx);
        fsLock();
        if (!sent) { allOk = false; break; }
    }
    f.close();
    fsUnlock();
    free(buf);
    return allOk;
}
