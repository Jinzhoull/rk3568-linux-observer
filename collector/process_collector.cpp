/*
 * 读取 /proc/PID/stat，越过带括号的 comm 后依次定位 utime、stime、线程数及 RSS。
 * sysconf 查询 tick 频率和页大小，将累计 CPU 时间与驻留页数转换为秒和 KiB。
 */
#include "collector/process_collector.h"

#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

ProcessCollector::ProcessCollector(pid_t pid)
    : pid_(pid)
{
}

void ProcessCollector::collect()
{
    // comm 字段可能包含空格和右括号，因此先从行末定位最后一个 ')'，
    // 再按空白解析其后的固定字段。
    const std::string stat_path = "/proc/" + std::to_string(pid_) + "/stat";
    std::ifstream stat_file(stat_path);
    std::string line;

    if (!std::getline(stat_file, line)) {
        valid_ = false;
        return;
    }

    const std::size_t command_end = line.rfind(')');
    if (command_end == std::string::npos || command_end + 2 >= line.size()) {
        valid_ = false;
        return;
    }

    std::istringstream fields(line.substr(command_end + 2));
    char state = 0;
    long parent_pid = 0;
    long process_group = 0;
    long session = 0;
    long controlling_terminal = 0;
    long terminal_process_group = 0;
    unsigned long flags = 0;
    unsigned long minflt = 0;
    unsigned long cminflt = 0;
    unsigned long majflt = 0;
    unsigned long cmajflt = 0;
    unsigned long long user_time_ticks = 0;
    unsigned long long system_time_ticks = 0;
    long long children_user_time = 0;
    long long children_system_time = 0;
    long priority = 0;
    long nice = 0;
    long thread_count = 0;
    long itrealvalue = 0;
    unsigned long long start_time = 0;
    unsigned long virtual_memory_bytes = 0;
    long long rss_pages = 0;

    // 从 state（stat 第 3 字段）开始依次读取，直到 rss（第 24 字段）。
    fields >> state >> parent_pid >> process_group >> session >>
        controlling_terminal >> terminal_process_group >> flags >> minflt >>
        cminflt >> majflt >> cmajflt >> user_time_ticks >> system_time_ticks >>
        children_user_time >> children_system_time >> priority >> nice >>
        thread_count >> itrealvalue >> start_time >> virtual_memory_bytes >> rss_pages;

    if (fields.fail() || rss_pages < 0 || thread_count < 0) {
        valid_ = false;
        return;
    }

    // 内核以 tick 和 page 为单位，转换为用户更容易理解的秒和 KiB。
    const long clock_ticks_per_second = sysconf(_SC_CLK_TCK);
    const long page_size_bytes = sysconf(_SC_PAGESIZE);
    if (clock_ticks_per_second <= 0 || page_size_bytes <= 0) {
        valid_ = false;
        return;
    }

    ProcessMetrics sample;
    sample.pid = pid_;
    sample.cpu_time_ticks = user_time_ticks + system_time_ticks;
    sample.cpu_time_seconds = static_cast<double>(sample.cpu_time_ticks) /
                              static_cast<double>(clock_ticks_per_second);
    sample.rss_kb = static_cast<unsigned long long>(rss_pages) *
                    static_cast<unsigned long long>(page_size_bytes) / 1024;
    sample.thread_count = thread_count;

    metrics_ = sample;
    valid_ = true;
}

const ProcessMetrics& ProcessCollector::metrics() const
{
    return metrics_;
}

bool ProcessCollector::is_valid() const
{
    return valid_;
}
