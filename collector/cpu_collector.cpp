/*
 * 读取 /proc/stat 总 CPU 行，解析累计 tick，保存当前样本作为下一周期基线。
 */
#include "collector/cpu_collector.h"

#include <fstream>
#include <sstream>
#include <string>

// 读取总 CPU 累计计数并尝试计算相邻两个样本的比例。读取失败时保留旧快照，同时把本轮标为无效。
void CpuCollector::collect()
{
    // /proc/stat 第一行以“cpu”开头，表示所有逻辑 CPU 的汇总。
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

    // 首次采样只建立基线，不输出有意义的使用率。
    if (has_previous_sample_) {
        // iowait等字段回退时重建基线，不让无符号下溢变成巨大利用率。
        cpu_interval(sample, previous_metrics_);
    }

    previous_metrics_ = sample;
    metrics_ = sample;
    has_previous_sample_ = true;
    valid_ = true;
}

const CpuMetrics& CpuCollector::metrics() const
{
    // 返回引用避免每次聚合时复制结构体。
    return metrics_;
}

// 报告最近一次文件读取与字段解析是否成功。区间百分比另由 CpuMetrics::interval_valid 标记。
bool CpuCollector::is_valid() const
{
    return valid_;
}
