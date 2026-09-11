#include "collector/cpu_collector.h"

#include <fstream>
#include <sstream>
#include <string>

namespace
{
unsigned long long total_time(const CpuMetrics& metrics)
{
    return metrics.user + metrics.nice + metrics.system + metrics.idle +
           metrics.iowait + metrics.irq + metrics.softirq;
}

unsigned long long idle_time(const CpuMetrics& metrics)
{
    return metrics.idle + metrics.iowait;
}
} // namespace

void CpuCollector::collect()
{
    std::ifstream stat_file("/proc/stat");
    std::string line;

    if (!std::getline(stat_file, line)) {
        valid_ = false;
        return;
    }

    std::istringstream line_stream(line);
    std::string cpu_label;
    CpuMetrics sample;
    line_stream >> cpu_label >> sample.user >> sample.nice >> sample.system >>
        sample.idle >> sample.iowait >> sample.irq >> sample.softirq;

    if (cpu_label != "cpu" || line_stream.fail()) {
        valid_ = false;
        return;
    }

    if (has_previous_sample_) {
        const unsigned long long total_delta = total_time(sample) - total_time(previous_metrics_);
        const unsigned long long idle_delta = idle_time(sample) - idle_time(previous_metrics_);

        if (total_delta != 0) {
            sample.usage_percent =
                100.0 * static_cast<double>(total_delta - idle_delta) /
                static_cast<double>(total_delta);
        }
    }

    previous_metrics_ = sample;
    metrics_ = sample;
    has_previous_sample_ = true;
    valid_ = true;
}

const CpuMetrics& CpuCollector::metrics() const
{
    return metrics_;
}

bool CpuCollector::is_valid() const
{
    return valid_;
}
