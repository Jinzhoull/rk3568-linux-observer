/*
 * 内存快照以 KiB 保存 Total、Available、Free，采集器提供最近值与有效标志。
 */
#pragma once

#include "collector/collector.h"

// /proc/meminfo 中以 KiB 表示的内存容量字段。
struct MemoryMetrics
{
    unsigned long long total_kb{0};
    // MemAvailable 估算无需交换便可分配的容量。MemFree 只统计当前空闲页。
    unsigned long long available_kb{0};
    unsigned long long free_kb{0};
};

class MemoryCollector : public Collector
{
public:
    // 扫描 /proc/meminfo 并提取所需字段。
    void collect() override;

    // 返回最近一次内存采样。
    const MemoryMetrics& metrics() const;
    // MemTotal 非零且文件解析成功时返回 true。
    bool is_valid() const;

private:
    MemoryMetrics metrics_{};
    bool valid_{false};
};
