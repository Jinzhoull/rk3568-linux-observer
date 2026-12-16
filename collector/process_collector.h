/*
 * 指定 PID 的进程快照：累计 CPU tick/秒、RSS KiB 和线程数。
 */
#pragma once

#include "collector/collector.h"

#include <sys/types.h>

// /proc/<pid>/stat 中进程级 CPU、常驻内存和线程信息。
struct ProcessMetrics
{
    pid_t pid{0};
    // cpu_time_ticks 为 utime+stime，cpu_time_seconds 为同一累计时间转换后的秒值。
    unsigned long long cpu_time_ticks{0};
    double cpu_time_seconds{0.0};
    // RSS 为当前驻留物理内存，单位 KiB。thread_count 为当前线程数。
    unsigned long long rss_kb{0};
    long thread_count{0};
};

class ProcessCollector : public Collector
{
public:
    // 绑定一个目标 PID；目标消失时下一次采样会标记为无效。
    explicit ProcessCollector(pid_t pid);

    // 读取并解析 /proc/<pid>/stat。
    void collect() override;

    // 返回最近一次进程采样。
    const ProcessMetrics& metrics() const;
    // 目标文件和系统页大小/时钟频率均有效时返回 true。
    bool is_valid() const;

private:
    pid_t pid_;
    ProcessMetrics metrics_{};
    bool valid_{false};
};
