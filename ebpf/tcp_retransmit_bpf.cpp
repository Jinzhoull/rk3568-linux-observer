#include "ebpf/tcp_retransmit_bpf.h"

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
// 允许 libbpf 创建所需 BPF 对象内存。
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

TcpRetransmitBpf::TcpRetransmitBpf(BoundedQueue<Metric>& metric_queue)
    : metric_queue_(metric_queue)
{
}

TcpRetransmitBpf::~TcpRetransmitBpf()
{
    cleanup();
}

void TcpRetransmitBpf::start(const std::string& object_path)
{
    // 传统加载流程：打开、验证并加载 object，再挂载 tracepoint。
    if (object_ != nullptr) {
        throw std::logic_error("TCP retransmit eBPF loader has already been started");
    }

    raise_memlock_limit();

    object_ = bpf_object__open_file(object_path.c_str(), nullptr);
    const long open_error = libbpf_get_error(object_);
    if (object_ == nullptr || open_error != 0) {
        object_ = nullptr;
        if (open_error == 0) {
            throw std::runtime_error("Unable to open TCP retransmit BPF object");
        }
        throw libbpf_error("Unable to open TCP retransmit BPF object", open_error);
    }

    const int load_result = bpf_object__load(object_);
    if (load_result != 0) {
        cleanup();
        throw libbpf_error("Unable to load TCP retransmit BPF object", load_result);
    }

    bpf_program* program =
        bpf_object__find_program_by_name(object_, "handle_tcp_retransmit");
    if (program == nullptr) {
        cleanup();
        throw std::runtime_error("Unable to find handle_tcp_retransmit BPF program");
    }

    link_ = bpf_program__attach_tracepoint(program, "tcp", "tcp_retransmit_skb");
    const long link_error = libbpf_get_error(link_);
    if (link_ == nullptr || link_error != 0) {
        link_ = nullptr;
        cleanup();
        if (link_error == 0) {
            throw std::runtime_error("Unable to attach tcp_retransmit_skb tracepoint");
        }
        throw libbpf_error("Unable to attach tcp_retransmit_skb tracepoint", link_error);
    }

    counts_map_fd_ =
        bpf_object__find_map_fd_by_name(object_, "tcp_retransmit_counts");
    if (counts_map_fd_ < 0) {
        cleanup();
        throw std::runtime_error("Unable to find TCP retransmit count map");
    }

    const int possible_cpu_count = libbpf_num_possible_cpus();
    if (possible_cpu_count <= 0) {
        cleanup();
        throw std::runtime_error("Unable to determine possible CPU count");
    }

    previous_counts_.assign(static_cast<std::size_t>(possible_cpu_count), 0);
}

bool TcpRetransmitBpf::collect()
{
    // 只上传当前周期差值，不上传每个原始重传事件。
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

std::size_t TcpRetransmitBpf::dropped_metric_count() const
{
    return dropped_metric_count_;
}

std::size_t TcpRetransmitBpf::map_read_error_count() const
{
    return map_read_error_count_;
}

bool TcpRetransmitBpf::read_counts(std::vector<std::uint64_t>& counts)
{
    // PERCPU ARRAY 的结果由用户态按 CPU 汇总和做差分。
    counts.assign(previous_counts_.size(), 0);
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(counts_map_fd_, &key, counts.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }
    return true;
}

void TcpRetransmitBpf::enqueue_stats(
    std::int32_t cpu,
    std::uint64_t retransmit_count,
    std::chrono::system_clock::time_point captured_at)
{
    const TcpRetransmitStats tcp_stats{cpu, retransmit_count};
    Metric metric{MetricType::TcpRetransmitStats, tcp_stats, true, captured_at};
    if (metric_queue_.push(std::move(metric)) == PushResult::DroppedFull) {
        ++dropped_metric_count_;
    }
}

void TcpRetransmitBpf::cleanup()
{
    // 释放 link 和 object，避免退出后 tracepoint 仍保留挂载。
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
