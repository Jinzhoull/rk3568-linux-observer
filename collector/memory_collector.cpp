/*
 * 从 /proc/meminfo 提取三个内存字段，total 非零后更新有效快照。
 */
#include "collector/memory_collector.h"

#include <fstream>
#include <string>

// 按字段名提取总量、可用量和空闲量。当前实现以总量非零作为提交本次快照的条件。
void MemoryCollector::collect()
{
    // meminfo 每行格式为“字段: 数值 单位”；只提取项目关心的三个字段。
    std::ifstream meminfo_file("/proc/meminfo");
    MemoryMetrics sample;
    std::string key;
    unsigned long long value_kb = 0;
    std::string unit;

    while (meminfo_file >> key >> value_kb >> unit) {
        if (key == "MemTotal:") {
            sample.total_kb = value_kb;
        } else if (key == "MemAvailable:") {
            sample.available_kb = value_kb;
        } else if (key == "MemFree:") {
            sample.free_kb = value_kb;
        }
    }

    if (sample.total_kb == 0) {
        valid_ = false;
        return;
    }

    metrics_ = sample;
    valid_ = true;
}

// 返回采集器持有的最近快照引用。
const MemoryMetrics& MemoryCollector::metrics() const
{
    return metrics_;
}

// 本次采集读到非零 MemTotal 时返回 true。
bool MemoryCollector::is_valid() const
{
    return valid_;
}
