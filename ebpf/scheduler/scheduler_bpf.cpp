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

extern "C" int bpf_map_lookup_elem(int fd, const void* key, void* value);

namespace
{
// BPF map/program 加载通常需要提高 memlock 限制。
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
} // namespace

SchedulerBpf::SchedulerBpf(BoundedQueue<Metric>& metric_queue)
    : metric_queue_(metric_queue)
{
}

SchedulerBpf::~SchedulerBpf()
{
    cleanup();
}

void SchedulerBpf::start(const std::string& object_path)
{
    // 启动顺序是 open → load → attach → 查找 map → 建立快照基线。
    if (object_ != nullptr) {
        throw std::logic_error("Scheduler eBPF loader has already been started");
    }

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

    int result = bpf_object__load(object_);
    if (result != 0) {
        cleanup();
        throw libbpf_error("Unable to load scheduler BPF object", result);
    }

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

    const int possible_cpu_count = libbpf_num_possible_cpus();
    if (possible_cpu_count <= 0) {
        cleanup();
        throw std::runtime_error("Unable to determine possible CPU count");
    }

    previous_counts_.assign(static_cast<std::size_t>(possible_cpu_count), 0);
}

bool SchedulerBpf::collect()
{
    // map 保存生命周期累计值，这里只把本周期增量转换成 Metric。
    if (counts_map_fd_ < 0) {
        ++map_read_error_count_;
        return false;
    }

    std::vector<std::uint64_t> current_counts;
    if (!read_counts(current_counts)) {
        return false;
    }
    const auto captured_at = std::chrono::system_clock::now();
    std::uint64_t total_count = 0;

    for (std::size_t cpu = 0; cpu < current_counts.size(); ++cpu) {
        const std::uint64_t current = current_counts[cpu];
        const std::uint64_t previous = previous_counts_[cpu];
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
    return true;
}

std::size_t SchedulerBpf::dropped_metric_count() const
{
    return dropped_metric_count_;
}

std::size_t SchedulerBpf::map_read_error_count() const
{
    return map_read_error_count_;
}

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

void SchedulerBpf::enqueue_stats(
    std::int32_t cpu,
    std::uint64_t context_switch_count,
    std::chrono::system_clock::time_point captured_at)
{
    const SchedulerStats scheduler_stats{cpu, context_switch_count};
    Metric metric{MetricType::SchedulerStats, scheduler_stats, true, captured_at};
    if (metric_queue_.push(std::move(metric)) == PushResult::DroppedFull) {
        ++dropped_metric_count_;
    }
}

void SchedulerBpf::cleanup()
{
    // 先销毁 tracepoint link，再关闭 object，确保程序先卸载。
    if (link_ != nullptr) {
        bpf_link__destroy(link_);
        link_ = nullptr;
    }
    if (object_ != nullptr) {
        bpf_object__close(object_);
        object_ = nullptr;
    }
    counts_map_fd_ = -1;
    previous_counts_.clear();
}
