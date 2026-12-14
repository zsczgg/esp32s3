/**
 * ESP32 本机 LittleFS 暂存引擎（10MB 分区，断电不丢失）
 * 文件命名规则：/jobs/j_<序号6位>.bin，简洁无索引损坏风险。
 */
#pragma once
#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>

#define STORAGE_LIST_MAX 12

struct StoredJob {
    uint32_t id;
    uint32_t bytes;
    char     filename[32];  // 不含路径，如 "j_000001.bin"
};

struct StorageStats {
    bool     mounted;
    uint32_t totalKB;
    uint32_t usedKB;
    uint16_t jobCount;
};

bool         storage_init();
StorageStats storage_stats();

// 流式写入一票到本地 Flash
bool   storage_job_begin(uint32_t* outId);
bool   storage_job_write(const uint8_t* data, size_t len);
bool   storage_job_end(bool commit);

// 列表与管理（按最新倒序返回）
int    storage_list(StoredJob* out, int maxN);
bool   storage_delete(const char* filename);
int    storage_clear_all();

// 流式读取某个暂存文件，通过回调分块发送（返回 true 表示整文件回调都成功）
typedef bool (*ChunkSenderCb)(const uint8_t* data, size_t len, uint16_t seq, bool isFinal, void* ctx);
bool   storage_stream_job(const char* filename, size_t chunkSize, ChunkSenderCb cb, void* ctx);
