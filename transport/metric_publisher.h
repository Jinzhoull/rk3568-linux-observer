#pragma once

#include "metric/metric.h"

#include <vector>

class MetricPublisher
{
public:
    virtual ~MetricPublisher() = default;

    virtual bool publish(const std::vector<Metric>& metrics) = 0;
};
