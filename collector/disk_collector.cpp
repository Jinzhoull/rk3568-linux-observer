#include "collector/disk_collector.h"

#include <fstream>
#include <sstream>
#include <string>
#include <utility>

void DiskCollector::collect()
{
    std::ifstream diskstats_file("/proc/diskstats");
    std::vector<DiskMetrics> sample;
    std::string line;

    while (std::getline(diskstats_file, line)) {
        std::istringstream line_stream(line);
        unsigned int major = 0;
        unsigned int minor = 0;
        DiskMetrics metrics;
        unsigned long long reads_merged = 0;
        unsigned long long sectors_read = 0;
        unsigned long long reading_time_ms = 0;
        unsigned long long writes_merged = 0;
        unsigned long long sectors_written = 0;
        unsigned long long writing_time_ms = 0;

        line_stream >> major >> minor >> metrics.device >> metrics.read_operations >>
            reads_merged >> sectors_read >> reading_time_ms >>
            metrics.write_operations >> writes_merged >> sectors_written >>
            writing_time_ms;

        if (line_stream.fail()) {
            continue;
        }

        constexpr unsigned long long bytes_per_sector = 512;
        metrics.read_bytes = sectors_read * bytes_per_sector;
        metrics.write_bytes = sectors_written * bytes_per_sector;
        sample.push_back(metrics);
    }

    if (!diskstats_file.eof()) {
        valid_ = false;
        return;
    }

    previous_metrics_ = metrics_;
    has_previous_sample_ = !previous_metrics_.empty();
    metrics_ = std::move(sample);
    valid_ = true;
}

const std::vector<DiskMetrics>& DiskCollector::metrics() const
{
    return metrics_;
}

const std::vector<DiskMetrics>& DiskCollector::previous_metrics() const
{
    return previous_metrics_;
}

bool DiskCollector::has_previous_sample() const
{
    return has_previous_sample_;
}

bool DiskCollector::is_valid() const
{
    return valid_;
}
