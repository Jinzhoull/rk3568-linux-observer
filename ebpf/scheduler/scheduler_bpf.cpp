/*
 * 加载调度 BPF 程序并读取上下文切换累计值，每周期输出差分值与总计。
 * 唤醒延迟使用 epoch 换槽协议，旧槽汇总后清零，并随 Metric 上报采样窗口。
 */
#include "ebpf/scheduler/scheduler_bpf.h"

#include <bpf/libbpf.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include <sys/resource.h>
#include <time.h>

extern "C" int bpf_map_lookup_elem(int fd, const void* key, void* value);
extern "C" int bpf_map_update_elem(int fd, const void* key, const void* value, __u64 flags);
extern "C" int bpf_map_delete_elem(int fd, const void* key);

namespace
{
// 读取板端单调时钟纳秒值，供统计窗口使用。
std::uint64_t monotonic_ns()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec;
}
// 提高锁定内存上限，供旧内核创建 BPF 程序和 Map。
void raise_memlock_limit()
{
    const rlimit limit{RLIM_INFINITY, RLIM_INFINITY};
    if (setrlimit(RLIMIT_MEMLOCK, &limit) != 0) {
        throw std::runtime_error(std::string("Unable to raise RLIMIT_MEMLOCK: ") +
                                 std::strerror(errno));
    }
}

// 将 libbpf 的负错误码转换成包含操作名的异常。
std::runtime_error libbpf_error(const std::string& operation, long error)
{
    return std::runtime_error(operation + ": " +
                              std::strerror(static_cast<int>(-error)));
}
} // namespace

// 绑定结果队列，BPF object 由 start 打开。
SchedulerBpf::SchedulerBpf(BoundedQueue<Metric>& metric_queue)
    : metric_queue_(metric_queue)
{
}

// 析构时释放挂载和 Map。
SchedulerBpf::~SchedulerBpf()
{
    cleanup();
}

// 加载 object，挂载切换、唤醒和退出事件并设置活动槽。
void SchedulerBpf::start(const std::string& object_path)
{
    // 启动顺序是 open → load → attach → 查找 map → 建立快照基线。
    // 防重复启动
    if (object_ != nullptr) {
        throw std::logic_error("Scheduler eBPF loader has already been started");
    }

    //提高内存上限，防止加载map报错
    raise_memlock_limit();

    object_ = bpf_object__open_file(object_path.c_str(), nullptr);
    const long open_error = libbpf_get_error(object_);
    if (object_ == nullptr || open_error != 0) {
        object_ = nullptr;
        if (open_error == 0) {
            throw std::runtime_error("Unable to open scheduler BPF object");
        }
        throw libbpf_error("Unable to open scheduler BPF object", open_error);
    }

    int result = bpf_object__load(object_); // 加载时创建 Map 并验证程序。
    if (result != 0) {
        cleanup();
        throw libbpf_error("Unable to load scheduler BPF object", result);
    }

    // 找到 sched_switch 程序并挂载到 tracepoint/sched/sched_switch。
    bpf_program* program =
        bpf_object__find_program_by_name(object_, "handle_sched_switch");
    if (program == nullptr) {
        cleanup();
        throw std::runtime_error("Unable to find handle_sched_switch BPF program");
    }

    link_ = bpf_program__attach_tracepoint(program, "sched", "sched_switch");
    const long link_error = libbpf_get_error(link_);
    if (link_ == nullptr || link_error != 0) {
        link_ = nullptr;
        cleanup();
        if (link_error == 0) {
            throw std::runtime_error("Unable to attach sched_switch tracepoint");
        }
        throw libbpf_error("Unable to attach sched_switch tracepoint", link_error);
    }

    counts_map_fd_ = bpf_object__find_map_fd_by_name(object_, "switch_counts");
    if (counts_map_fd_ < 0) {
        cleanup();
        throw std::runtime_error("Unable to find scheduler switch count map");
    }

    const int possible_cpu_count = libbpf_num_possible_cpus(); // per-CPU Map 的读缓冲要覆盖所有可能的 CPU。
    if (possible_cpu_count <= 0 || possible_cpu_count > 4096) {
        cleanup();
        throw std::runtime_error("Unable to determine possible CPU count");
    }

    //4 个 wake 相关 map + 3 个 tracepoint
    previous_counts_.assign(static_cast<std::size_t>(possible_cpu_count), 0);
    epoch_fd_ = bpf_object__find_map_fd_by_name(object_, "wake_epoch");
    hist_fd_ = bpf_object__find_map_fd_by_name(object_, "wake_histograms");
    inflight_fd_ = bpf_object__find_map_fd_by_name(object_, "wake_inflight");
    diagnostics_fd_ = bpf_object__find_map_fd_by_name(object_, "wake_diagnostics");
    const char* events[] = {"sched_process_exit", "sched_wakeup", "sched_wakeup_new"};
    const char* names[] = {"handle_sched_exit", "handle_sched_wakeup", "handle_sched_wakeup_new"};
    for (std::size_t i = 0; i < latency_links_.size(); ++i) {
        auto* extra = bpf_object__find_program_by_name(object_, names[i]);
        if (!extra || epoch_fd_ < 0 || hist_fd_ < 0 || inflight_fd_ < 0 || diagnostics_fd_ < 0) {
            cleanup();
            throw std::runtime_error("Missing wakeup-to-run program/map");
        }
        auto* attached = bpf_program__attach_tracepoint(extra, "sched", events[i]);
        const long error = libbpf_get_error(attached);
        if (!attached || error) {
            cleanup();
            throw std::runtime_error(std::string("Unable to attach ") + events[i]);
        }
        latency_links_[i] = attached;
    }
    const std::uint32_t key = 0;
    if (bpf_map_update_elem(epoch_fd_, &key, &epoch_, 0) != 0) {
        cleanup();
        throw std::runtime_error("Unable to enable wakeup-to-run histogram");
    }
    active_start_ns_ = monotonic_ns();
}

// 读取延迟窗口并上报各 CPU 和全核切换增量。两类采集都成功时返回 true。
bool SchedulerBpf::collect()
{
    const bool latency_ok = collect_latency();
    // map 保存生命周期累计值，这里只把本周期增量转换成 Metric。
    if (counts_map_fd_ < 0) {
        ++map_read_error_count_;
        return false;
    }

    // 读取所有 CPU 的累计切换值
    std::vector<std::uint64_t> current_counts;
    if (!read_counts(current_counts)) {
        return false;
    }
    const auto captured_at = std::chrono::system_clock::now();
    std::uint64_t total_count = 0;

    for (std::size_t cpu = 0; cpu < current_counts.size(); ++cpu) {
        const std::uint64_t current = current_counts[cpu];
        const std::uint64_t previous = previous_counts_[cpu];
        // 累计计数回退时，用当前读数作为新一段的增量。
        const std::uint64_t interval_count =
            current >= previous ? current - previous : current;

        if (std::numeric_limits<std::uint64_t>::max() - total_count < interval_count) {
            total_count = std::numeric_limits<std::uint64_t>::max();
        } else {
            total_count += interval_count;
        }

        enqueue_stats(static_cast<std::int32_t>(cpu), interval_count, captured_at);
    }

    enqueue_stats(-1, total_count, captured_at);
    previous_counts_ = current_counts;
    return latency_ok;
}

// 上报延迟分布及源端窗口。失败也上报 available=false，供接收端清掉旧值。
void SchedulerBpf::enqueue_latency(const SchedulerLatencyStats& stats, bool available,
                                  std::uint64_t start_ns, std::uint64_t end_ns)
{
    Metric metric{MetricType::SchedulerLatency, stats, available,
                  std::chrono::system_clock::now(), start_ns, end_ns};
    if (!metric_queue_.push(std::move(metric)))
        ++dropped_metric_count_;
}

// 冻结、读取并清空旧槽。读取或清零失败时，下轮继续处理 pending 槽。
bool SchedulerBpf::collect_latency()
{
    const std::uint32_t key = 0;
    const auto cpus = previous_counts_.size();
    // 共用失败出口，通知接收端没有有效延迟数据。
    auto unavailable = [&]() {
        enqueue_latency({}, false, pending_start_ns_, pending_end_ns_);
        return false;
    };
    if (!pending_) {
        // 非阻塞取得所有可能CPU的预留。冲突则释放后有限重试，绝不等待BPF自旋。
        // Hash map helper内部桶锁保证内存顺序；所有旧写者完成后才能换代。
        std::vector<std::uint32_t> reserved;
        const std::uint32_t flag = 1;
        bool locked = false;
        for (unsigned int retry = 0; retry < 8; ++retry) {
            for (std::uint32_t cpu = 0; cpu < cpus; ++cpu) {
                if (bpf_map_update_elem(inflight_fd_, &cpu, &flag, 1 /* BPF_NOEXIST */) != 0) break;
                reserved.push_back(cpu);
            }
            if (reserved.size() == cpus) { locked = true; break; }
            for (auto cpu : reserved) bpf_map_delete_elem(inflight_fd_, &cpu);
            reserved.clear();
        }
        if (!locked) return unavailable();
        const std::uint64_t next_epoch = epoch_ + 1;
        if (bpf_map_update_elem(epoch_fd_, &key, &next_epoch, 0) != 0) {
            for (auto cpu : reserved) bpf_map_delete_elem(inflight_fd_, &cpu);
            ++map_read_error_count_;
            return unavailable();
        }
        pending_slot_ = epoch_ & 1;
        pending_start_ns_ = active_start_ns_;
        pending_end_ns_ = monotonic_ns();
        active_start_ns_ = pending_end_ns_;
        epoch_ = next_epoch;
        pending_ = true;
        // 尽早释放；后续写者只会写新槽，旧槽可无并发读出，不需读后清活动槽。
        for (auto cpu : reserved) {
            if (bpf_map_delete_elem(inflight_fd_, &cpu) != 0) ++map_read_error_count_;
        }
    }
    std::vector<wake_histogram> values(cpus);
    std::vector<wake_diagnostics> diagnostics(cpus);
    if (bpf_map_lookup_elem(hist_fd_, &pending_slot_, values.data()) != 0 ||
        bpf_map_lookup_elem(diagnostics_fd_, &key, diagnostics.data()) != 0) {
        ++map_read_error_count_;
        return unavailable();
    }
    SchedulerLatencyStats stats;
    const bool valid = summarize_wakeup(values, stats);
    for (const auto& diag : diagnostics) {
        stats.diagnostics.duplicate += diag.duplicate;
        stats.diagnostics.update_failed += diag.update_failed;
        stats.diagnostics.map_full += diag.map_full;
        stats.diagnostics.unmatched += diag.unmatched;
        stats.diagnostics.invalid_latency += diag.invalid_latency;
        stats.diagnostics.exit_cleanup += diag.exit_cleanup;
        stats.diagnostics.rotation_drop += diag.rotation_drop;
        stats.diagnostics.running_wakeup += diag.running_wakeup;
    }
    std::vector<wake_histogram> zeros(cpus);
    if (bpf_map_update_elem(hist_fd_, &pending_slot_, zeros.data(), 0) != 0) {
        ++map_read_error_count_;
        return unavailable();
    }
    pending_ = false;
    if (!valid) ++map_read_error_count_;
    enqueue_latency(stats, valid, pending_start_ns_, pending_end_ns_);
    return valid;
}

// 返回队列满造成的指标丢弃数。
std::size_t SchedulerBpf::dropped_metric_count() const
{
    return dropped_metric_count_;
}

// 返回 Map 操作与直方图校验错误数。
std::size_t SchedulerBpf::map_read_error_count() const
{
    return map_read_error_count_;
}

// 读取键 0 的所有 CPU 累计切换值，失败时返回 false。
bool SchedulerBpf::read_counts(std::vector<std::uint64_t>& counts)
{
    // libbpf 返回的 PERCPU ARRAY 数据按可能 CPU 顺序连续存放。
    counts.assign(previous_counts_.size(), 0);
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(counts_map_fd_, &key, counts.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }
    return true;
}

// 入队一条切换计数，cpu=-1 表示全核。
void SchedulerBpf::enqueue_stats(
    std::int32_t cpu,
    std::uint64_t context_switch_count,
    std::chrono::system_clock::time_point captured_at)
{
    const SchedulerStats scheduler_stats{cpu, context_switch_count};
    Metric metric{MetricType::SchedulerStats, scheduler_stats, true, captured_at};
    if (!metric_queue_.push(std::move(metric))) {
        ++dropped_metric_count_;
    }
}

// 卸载各事件，再关闭 object 并清空旧句柄。
void SchedulerBpf::cleanup()
{
    // 先销毁 tracepoint link，再关闭 object，确保程序先卸载。
    for (auto iterator = latency_links_.rbegin(); iterator != latency_links_.rend(); ++iterator) {
        if (*iterator) bpf_link__destroy(*iterator);
        *iterator = nullptr;
    }
    if (link_ != nullptr) {
        bpf_link__destroy(link_);
        link_ = nullptr;
    }
    if (object_ != nullptr) {
        bpf_object__close(object_);
        object_ = nullptr;
    }
    counts_map_fd_ = -1;
    epoch_fd_ = hist_fd_ = inflight_fd_ = diagnostics_fd_ = -1;
    pending_ = false;
    previous_counts_.clear();
}
