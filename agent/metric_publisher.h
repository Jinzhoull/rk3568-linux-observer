/*
 * 发布器抽象接口：接收一批 Metric，返回本次发布是否成功。
 */
#pragma once

#include "agent/metric.h"

#include <vector>

// 指标传输抽象；Aggregator 不依赖具体网络协议实现。
class MetricPublisher
{
public:
    virtual ~MetricPublisher() = default;

    // 发布一批指标；返回 false 只表示本次发送失败，不要求主流程退出。
    virtual bool publish(const std::vector<Metric>& metrics) = 0;
};
