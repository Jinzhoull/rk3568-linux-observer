/*
 * 加载重传与 RST 程序，读取 per-CPU 累计 Map，计算各 CPU 和总计的周期速率。
 */
#include "ebpf/tcp/tcp_retransmit_bpf.h"
#include "ebpf/common/frozen_histogram.h"
#include <iostream>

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

// 将 libbpf 的负错误码转换成包含操作名的异常。
std::runtime_error libbpf_error(const std::string& operation, long error)
{
    return std::runtime_error(operation + ": " +
                              std::strerror(static_cast<int>(-error)));
}
} // namespace

// 绑定结果队列，实际加载由 start 完成。
TcpRetransmitBpf::TcpRetransmitBpf(BoundedQueue<Metric>& metric_queue)
    : metric_queue_(metric_queue)
{
}

// 析构时解除挂载并关闭 object。
TcpRetransmitBpf::~TcpRetransmitBpf()
{
    cleanup();
}

// 挂载必需的重传事件，并尝试挂载可选的发送和接收 RST。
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

    previous_counts_.assign(static_cast<std::size_t>(possible_cpu_count), {});
    const char* names[]={"handle_tcp_send_reset","handle_tcp_receive_reset"};
    const char* events[]={"tcp_send_reset","tcp_receive_reset"};
    reset_available_=true;
    for(std::size_t i=0;i<reset_links_.size();++i) {
        auto* extra=bpf_object__find_program_by_name(object_,names[i]);
        auto* attached=extra ? bpf_program__attach_tracepoint(extra,"tcp",events[i]) : nullptr;
        if(!attached || libbpf_get_error(attached)) {
            reset_available_=false;
            std::cerr << "TCP reset observation unavailable: " << events[i] << std::endl;
        } else reset_links_[i]=attached;
    }
}

// 读取计数并上报各 CPU 与全核的窗口增量和速率。
bool TcpRetransmitBpf::collect()
{
    std::vector<tcp_counter_value> current;
    const auto now=metric_monotonic_ns();
    if(!read_counts(current)) {
        TcpRetransmitStats unavailable;
        enqueue_stats(unavailable,false,previous_ns_,now);
        return false;
    }
    // 分别汇总本次与上次各 CPU 的累计值。
    tcp_counter_value total{},previous_total{};
    // 全核速率失效标记，涵盖加法溢出或任一 CPU 计数回退。
    bool overflow=false;
    // 在可表示的范围内累加全核计数。
    auto add=[&](auto& target,auto value) {
        if(value>std::numeric_limits<std::uint64_t>::max()-target) overflow=true;
        else target+=value;
    };
    for(std::size_t cpu=0;cpu<current.size();++cpu) {
        TcpRetransmitStats stats;
        stats.cpu=static_cast<std::int32_t>(cpu);
        stats.cumulative=current[cpu];
        stats.reset_available=reset_available_;
        stats.rates=tcp_rate_delta(current[cpu],previous_counts_[cpu],previous_ns_,now,has_previous_);
        stats.retransmit_count=stats.rates.count.retransmit;
        enqueue_stats(stats,true,previous_ns_,now);
        add(total.retransmit,current[cpu].retransmit);
        add(total.reset_sent,current[cpu].reset_sent);
        add(total.reset_received,current[cpu].reset_received);
        add(previous_total.retransmit,previous_counts_[cpu].retransmit);
        add(previous_total.reset_sent,previous_counts_[cpu].reset_sent);
        add(previous_total.reset_received,previous_counts_[cpu].reset_received);
        // 任一CPU计数回退都使全局窗口无效，不能被其他CPU增加值掩盖。
        if(has_previous_ && (current[cpu].retransmit<previous_counts_[cpu].retransmit ||
            current[cpu].reset_sent<previous_counts_[cpu].reset_sent ||
            current[cpu].reset_received<previous_counts_[cpu].reset_received)) overflow=true;
    }
    TcpRetransmitStats stats;
    stats.cumulative=total;
    stats.reset_available=reset_available_;
    stats.rates=tcp_rate_delta(total,previous_total,previous_ns_,now,has_previous_);
    if(overflow) {
        stats.rates={}; stats.rates.reason="counter_reset_or_overflow";
    }
    stats.retransmit_count=stats.rates.count.retransmit;
    enqueue_stats(stats,true,previous_ns_,now);
    previous_counts_=current; previous_ns_=now; has_previous_=true;
    return true;
}

// 返回队列满造成的指标丢弃数。
std::size_t TcpRetransmitBpf::dropped_metric_count() const
{
    return dropped_metric_count_;
}

// 返回读取 TCP 计数 Map 失败的次数。
std::size_t TcpRetransmitBpf::map_read_error_count() const
{
    return map_read_error_count_;
}

// 按可能 CPU 顺序将键 0 的累计计数填入 counts。
bool TcpRetransmitBpf::read_counts(std::vector<tcp_counter_value>& counts)
{
    // PERCPU ARRAY 的结果由用户态按 CPU 汇总和做差分。
    counts.assign(previous_counts_.size(), {});
    const std::uint32_t key = 0;
    if (bpf_map_lookup_elem(counts_map_fd_, &key, counts.data()) != 0) {
        ++map_read_error_count_;
        return false;
    }
    return true;
}

// 将一条 TCP 窗口数据入队，队列满时记录丢弃。
void TcpRetransmitBpf::enqueue_stats(TcpRetransmitStats stats,bool available,std::uint64_t start,std::uint64_t end)
{
    Metric metric{MetricType::TcpRetransmitStats,stats,available,std::chrono::system_clock::now(),start,end};
    if (!metric_queue_.push(std::move(metric))) {
        ++dropped_metric_count_;
    }
}

// 卸掉所有 TCP 挂载，再关闭 object 并清除读取句柄。
void TcpRetransmitBpf::cleanup()
{
    // 先卸载可选reset事件，不影响基础重传模块的异常隔离。
    for(auto*& link:reset_links_) { if(link) bpf_link__destroy(link); link=nullptr; }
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
