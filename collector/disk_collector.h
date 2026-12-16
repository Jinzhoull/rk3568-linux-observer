/*
 * 每个磁盘记录累计读写次数与字节数。
 */
#pragma once

#include "collector/collector.h"

#include <string>
#include <vector>

// 单个块设备从 /proc/diskstats 解析出的累计计数。
struct DiskMetrics
{
    std::string device;
    unsigned long long read_operations{0};
    unsigned long long write_operations{0};
    unsigned long long read_bytes{0};
    unsigned long long write_bytes{0};
};

class DiskCollector : public Collector
{
public:
    // 读取所有设备的累计读写操作数和扇区数。
    void collect() override;

    // 当前周期的设备列表。
    const std::vector<DiskMetrics>& metrics() const;
    // /proc/diskstats 是否完整读取成功。
    bool is_valid() const;

private:
    std::vector<DiskMetrics> metrics_;
    bool valid_{false};
};
