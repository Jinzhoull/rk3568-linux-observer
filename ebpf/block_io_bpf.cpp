#include "ebpf/block_io_bpf.h"

#include <bpf/libbpf.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include <sys/resource.h>

extern "C" int bpf_map_lookup_elem(int fd, const void* key, void* value);
extern "C" int bpf_map_update_elem(int fd,
                                     const void* key,
                                     const void* value,
                                     std::uint64_t flags);

namespace
{
// 传统 libbpf 加载前提升锁定内存上限。
void raise_memlock_limit()
{
    const rlimit limit{RLIM_INFINITY, RLIM_INFINITY};
    if (setrlimit(RLIMIT_MEMLOCK, &limit) != 0) {
        throw std::runtime_error(std::string("Unable to raise RLIMIT_MEMLOCK: ") +
                                 std::strerror(errno));
    }
}

std::runtime_error libbpf_error(const std::string& operation, long error)
{
    return std::runtime_error(operation + ": " +
                              std::strerror(static_cast<int>(-error)));
}

std::uint64_t counter_delta(std::uint64_t current, std::uint64_t previous)
{
    return current >= previous ? current - previous : current;
}

void saturating_add(std::uint64_t value, std::uint64_t& total)
{
    if (std::numeric_limits<std::uint64_t>::max() - total < value) {
        total = std::numeric_limits<std::uint64_t>::max();
    } else {
        total += value;
    }
}
} // namespace

BlockIOBpf::BlockIOBpf(BoundedQueue<Metric>& metric_queue)
    : metric_queue_(metric_queue)
{
}

BlockIOBpf::~BlockIOBpf()
{
    cleanup();
}

void BlockIOBpf::start(const std::string& object_path)
{
    // 两个 tracepoint 必须都挂载成功，才能得到完整的 issue/complete 延迟链路。
    if (object_ != nullptr) {
        throw std::logic_error("Block IO eBPF loader has already been started");
    }

    raise_memlock_limit();

    object_ = bpf_object__open_file(object_path.c_str(), nullptr);
    const long open_error = libbpf_get_error(object_);
    if (object_ == nullptr || open_error != 0) {
        object_ = nullptr;
        if (open_error == 0) {
            throw std::runtime_error("Unable to open Block IO BPF object");
        }
        throw libbpf_error("Unable to open Block IO BPF object", open_error);
    }

    const int load_result = bpf_object__load(object_);
    if (load_result != 0) {
        cleanup();
        throw libbpf_error("Unable to load Block IO BPF object", load_result);
    }

    bpf_program* issue_program =
        bpf_object__find_program_by_name(object_, "handle_block_rq_issue");
    bpf_program* complete_program =
        bpf_object__find_program_by_name(object_, "handle_block_rq_complete");
    if (issue_program == nullptr || complete_program == nullptr) {
        cleanup();
        throw std::runtime_error("Unable to find Block IO BPF programs");
    }

    issue_link_ =
        bpf_program__attach_tracepoint(issue_program, "block", "block_rq_issue");
    const long issue_link_error = libbpf_get_error(issue_link_);
    if (issue_link_ == nullptr || issue_link_error != 0) {
        issue_link_ = nullptr;
        cleanup();
        if (issue_link_error == 0) {
            throw std::runtime_error("Unable to attach block_rq_issue tracepoint");
        }
        throw libbpf_error("Unable to attach block_rq_issue tracepoint",
                           issue_link_error);
    }

    complete_link_ = bpf_program__attach_tracepoint(
        complete_program, "block", "block_rq_complete");
    const long complete_link_error = libbpf_get_error(complete_link_);
    if (complete_link_ == nullptr || complete_link_error != 0) {
        complete_link_ = nullptr;
        cleanup();
        if (complete_link_error == 0) {
            throw std::runtime_error("Unable to attach block_rq_complete tracepoint");
        }
        throw libbpf_error("Unable to attach block_rq_complete tracepoint",
                           complete_link_error);
    }

    stats_map_fd_ = bpf_object__find_map_fd_by_name(object_, "block_io_stats");
    if (stats_map_fd_ < 0) {
        cleanup();
        throw std::runtime_error("Unable to find Block IO statistics map");
    }

    interval_max_map_fd_ = bpf_object__find_map_fd_by_name(
        object_, "block_io_interval_max_latency");
    if (interval_max_map_fd_ < 0) {
        cleanup();
        throw std::runtime_error("Unable to find Block IO interval max latency map");
    }

    diagnostics_map_fd_ = bpf_object__find_map_fd_by_name(object_, "block_io_diagnostics");
    if (diagnostics_map_fd_ < 0) {
        cleanup();
        throw std::runtime_error("Unable to find Block IO diagnostics map");
    }

    const int possible_cpu_count = libbpf_num_possible_cpus();
    if (possible_cpu_count <= 0) {
        cleanup();
        throw std::runtime_error("Unable to determine possible CPU count");
    }

    previous_stats_.assign(static_cast<std::size_t>(possible_cpu_count), {});
}

bool BlockIOBpf::collect()
{
    // 累计 map 做差分，周期 max map 则读取后立即清零。
    if (stats_map_fd_ < 0 || interval_max_map_fd_ < 0) {
        ++map_read_error_count_;
        return false;
    }

    std::vector<BlockIOCounterValue> current_stats;
    std::uint64_t max_latency_us = 0;
    if (!read_stats(current_stats) || !read_interval_max_latency(max_latency_us) ||
        !reset_interval_max_latency()) {
        return false;
    }
    std::uint64_t interval_io_count = 0;
    std::uint64_t interval_total_latency_us = 0;

    for (std::size_t cpu = 0; cpu < current_stats.size(); ++cpu) {
        const BlockIOCounterValue& current = current_stats[cpu];
        const BlockIOCounterValue& previous = previous_stats_[cpu];

        saturating_add(counter_delta(current.io_count, previous.io_count),
                       interval_io_count);
        saturating_add(counter_delta(current.total_latency_us,
                                     previous.total_latency_us),
                       interval_total_latency_us);
    }

    BlockIOStats block_io_stats;
    block_io_stats.io_count = interval_io_count;
    if (interval_io_count != 0) {
        block_io_stats.avg_latency_us =
            static_cast<double>(interval_total_latency_us) /
            static_cast<double>(interval_io_count);
    }
    block_io_stats.max_latency_us = max_latency_us;

    Metric metric{MetricType::BlockIOStats,
                  block_io_stats,
                  true,
                  std::chrono::system_clock::now()};
    if (metric_queue_.push(std::move(metric)) == PushResult::DroppedFull) {
        ++dropped_metric_count_;
    }

    previous_stats_ = current_stats;
    return true;
}

std::size_t BlockIOBpf::dropped_metric_count() const
{
    return dropped_metric_count_;
}

std::size_t BlockIOBpf::map_read_error_count() const
{
    return map_read_error_count_;
}

bool BlockIOBpf::read_diagnostics(BlockIODiagnosticStats& diagnostics)
{
    // 诊断值仅在退出时汇总打印，不进入正常 Metric 数据流。
    if (diagnostics_map_fd_ < 0 || previous_stats_.empty()) {
        ++map_read_error_count_;
        return false;
    }

    std::vector<BlockIODiagnosticCounterValue> per_cpu_diagnostics(
        previous_stats_.size());
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(diagnostics_map_fd_, &key, per_cpu_diagnostics.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }

    diagnostics = {};
    for (const BlockIODiagnosticCounterValue& value : per_cpu_diagnostics) {
        saturating_add(value.block_unmatched_complete_count,
                       diagnostics.block_unmatched_complete_count);
        saturating_add(value.block_start_map_update_fail_count,
                       diagnostics.block_start_map_update_fail_count);
        saturating_add(value.block_start_map_full_count,
                       diagnostics.block_start_map_full_count);
        saturating_add(value.issue_success_count, diagnostics.issue_success_count);
        saturating_add(value.complete_lookup_success_count,
                       diagnostics.complete_lookup_success_count);
        saturating_add(value.complete_lookup_fail_count,
                       diagnostics.complete_lookup_fail_count);
    }
    return true;
}

bool BlockIOBpf::read_stats(std::vector<BlockIOCounterValue>& stats)
{
    // 一次 lookup 取回单 key 的所有 PERCPU 计数槽位。
    stats.assign(previous_stats_.size(), {});
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(stats_map_fd_, &key, stats.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }
    return true;
}

bool BlockIOBpf::read_interval_max_latency(std::uint64_t& max_latency_us)
{
    // 周期最大值是各 CPU 槽位中的最大值，而不是累计最大值。
    std::vector<std::uint64_t> per_cpu_max_latency(previous_stats_.size());
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(interval_max_map_fd_, &key, per_cpu_max_latency.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }

    max_latency_us = 0;
    for (const std::uint64_t value : per_cpu_max_latency) {
        max_latency_us = std::max(max_latency_us, value);
    }
    return true;
}

bool BlockIOBpf::reset_interval_max_latency()
{
    // 使用全零 PERCPU 数组重置下一个 timer 周期的 max 统计。
    std::vector<std::uint64_t> zero_values(previous_stats_.size(), 0);
    const std::uint32_t key = 0;
    if (bpf_map_update_elem(interval_max_map_fd_,
                            &key,
                            zero_values.data(),
                            BPF_ANY) != 0) {
        ++map_read_error_count_;
        return false;
    }
    return true;
}

void BlockIOBpf::cleanup()
{
    // 按 link → object 顺序释放两个 tracepoint 及其 BPF object。
    if (complete_link_ != nullptr) {
        bpf_link__destroy(complete_link_);
        complete_link_ = nullptr;
    }
    if (issue_link_ != nullptr) {
        bpf_link__destroy(issue_link_);
        issue_link_ = nullptr;
    }
    if (object_ != nullptr) {
        bpf_object__close(object_);
        object_ = nullptr;
    }
    stats_map_fd_ = -1;
    interval_max_map_fd_ = -1;
    diagnostics_map_fd_ = -1;
    previous_stats_.clear();
}
