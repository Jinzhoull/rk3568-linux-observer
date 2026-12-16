/*
 * 逐行解析 /proc/diskstats，把累计扇区数乘 512 转为累计字节数。
 */
#include "collector/disk_collector.h"

#include <fstream>
#include <sstream>
#include <string>
#include <utility>

// 读取各设备的累计计数，跳过字段不足的行，读到 EOF 后提交快照。
void DiskCollector::collect()
{
    std::ifstream diskstats_file("/proc/diskstats");
    std::vector<DiskMetrics> sample;
    std::string line;

    while (std::getline(diskstats_file, line)) {
        std::istringstream line_stream(line);
        // major/minor 标识设备。合并操作数与计时字段紧邻扇区数，读出这些列才能正确定位后面的统计。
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

        // diskstats 的扇区计数按 512 字节换算，和设备报告的逻辑块大小无关。
        constexpr unsigned long long bytes_per_sector = 512;
        metrics.read_bytes = sectors_read * bytes_per_sector;
        metrics.write_bytes = sectors_written * bytes_per_sector;
        sample.push_back(metrics);
    }

    if (!diskstats_file.eof()) {
        valid_ = false;
        return;
    }

    metrics_ = std::move(sample);
    valid_ = true;
}

// 借用本轮解析出的累计快照，引用由采集器持有。
const std::vector<DiskMetrics>& DiskCollector::metrics() const
{
    return metrics_;
}

// 最近一次扫描正常到达 EOF 时返回 true。单行解析错误已在扫描时跳过。
bool DiskCollector::is_valid() const
{
    return valid_;
}
