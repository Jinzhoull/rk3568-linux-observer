/*
 * 每个接口记录累计 RX/TX 字节与包数，采集器保存最近一次快照及读取状态。
 */
#pragma once

#include "collector/collector.h"

#include <string>
#include <vector>

// 单个网络接口从 /proc/net/dev 读取的累计收发计数。
struct NetworkInterfaceMetrics
{
    std::string interface_name;
    unsigned long long rx_bytes{0};
    unsigned long long tx_bytes{0};
    unsigned long long rx_packets{0};
    unsigned long long tx_packets{0};
};

class NetworkCollector : public Collector
{
public:
    // 读取所有接口的 RX/TX 字节数和包数。
    void collect() override;

    // 返回当前周期的接口列表。
    const std::vector<NetworkInterfaceMetrics>& metrics() const;
    // /proc/net/dev 是否读取并解析完成。
    bool is_valid() const;

private:
    std::vector<NetworkInterfaceMetrics> metrics_;
    bool valid_{false};
};
