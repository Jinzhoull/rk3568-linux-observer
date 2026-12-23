/*
 * 将 Metric 编码为逐行 JSON，通过非阻塞 socket 发送；poll 等待连接或可写事件。
 * 发送偏移 sent 跟踪已写字节；失败后关闭连接，下个采样批次再次尝试。
 */
#include "agent/tcp_metric_publisher.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
// socket 等待使用 1 秒超时参数；发送重试按本批 deadline 计算剩余等待时间。
constexpr int socket_timeout_ms = 1000;

// 将 socket 置为非阻塞，connect/send 均由 poll 配合完成。
bool set_nonblocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
}

// 等待 fd 出现指定事件。超时、异常或挂断时返回 false。
bool wait_for_socket_event(int fd, short events, int timeout_ms)
{
    // 以绝对 deadline 处理 EINTR，保证总等待时间不超过上限。
    pollfd descriptor{};
    descriptor.fd = fd;
    descriptor.events = events;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);

    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - now);
        const int remaining_ms = static_cast<int>(
            std::max<std::int64_t>(1, remaining.count()));
        const int result = poll(&descriptor, 1, remaining_ms);
        if (result > 0) {
            return (descriptor.revents & events) != 0 &&
                   (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
        }
        if (result == 0) {
            return false;
        }
        if (errno != EINTR) {
            return false;
        }
    }
}

// 给当前协议中的字符串字段添加所需转义，返回可嵌入双引号内的内容。
std::string json_escape(const std::string& value)
{
    // 当前指标字符串只需转义 JSON 的引号和反斜杠。
    std::ostringstream escaped;
    for (const char character : value) {
        if (character == '"' || character == '\\') {
            escaped << '\\';
        }
        escaped << character;
    }
    return escaped.str();
}

// 把 Metric 的墙钟采样时刻转换为 Unix 毫秒，作为 JSON 的 timestamp。
std::int64_t timestamp_to_milliseconds(const Metric& metric)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               metric.captured_at.time_since_epoch())
        .count();
}

const char* metric_type_name(MetricType type)
{
    // MetricType 到协议 type 字段的稳定映射。
    switch (type) {
    case MetricType::Cpu:
        return "cpu";
    case MetricType::Memory:
        return "memory";
    case MetricType::Disk:
        return "disk";
    case MetricType::Network:
        return "network";
    case MetricType::Process:
        return "process";
    case MetricType::SchedulerStats:
        return "scheduler_stats";
    case MetricType::SchedulerLatency:
        return "scheduler_latency";
    case MetricType::TcpRetransmitStats:
        return "tcp_retransmit_stats";
    case MetricType::BlockIOStats:
        return "block_io_stats";
    }
    return "unknown";
}


// 追加 Scheduler/Block 共用的延迟字段。数组索引对应桶，缺样本时可选的统计值编码为 null。
void append_latency(std::ostringstream& json,const LatencyDistribution& latency)
{
    json << ",\"sample_count\":" << latency.sample_count
         << ",\"unit\":\"us\",\"percentile_method\":\"bucket_upper_bound_clamped_to_max\"";
    // 局部编码器写入一个可空数字字段，区分有效的 0 和不存在的统计值。
    auto optional=[&](const char* name,const std::optional<double>& value) {
        json << ",\"" << name << "\":";
        if(value) json << *value; else json << "null";
    };
    optional("avg_us",latency.avg_us); optional("p50_us",latency.p50_us);
    optional("p95_us",latency.p95_us); optional("p99_us",latency.p99_us); optional("max_us",latency.max_us);
    json << ",\"histogram\":[";
    for(unsigned int i=0;i<WAKE_BUCKETS;++i) { if(i) json << ','; json << latency.histogram[i]; }
    json << "],\"bucket_upper_bounds_us\":[";
    for(unsigned int i=0;i<WAKE_BUCKETS;++i) { if(i) json << ','; json << wake_bucket_upper_us(i); }
    json << ']';
}

// 把一条 Metric 编成不含行末换行的 JSON。type 决定 value 的类型分支，调用者再追加记录分隔符。
std::string metric_to_json(const Metric& metric)
{
    // 保持一条 Metric 对应一行 JSON，便于 receiver 按换行拆包。
    std::ostringstream json;
    json << std::setprecision(15);
    json << "{\"type\":\"" << metric_type_name(metric.type)
         << "\",\"timestamp\":" << timestamp_to_milliseconds(metric)
         << ",\"available\":" << (metric.available ? "true" : "false");
    if (metric.window_start_ns && metric.window_end_ns > metric.window_start_ns)
        json << ",\"window_start_ns\":" << metric.window_start_ns
             << ",\"window_end_ns\":" << metric.window_end_ns;

    if (!metric.available) {
        json << '}';
        return json.str();
    }

    switch (metric.type) {
    case MetricType::Cpu: {
        const CpuMetrics& cpu = std::get<CpuMetrics>(metric.value);
        json << ",\"usage_percent\":" << cpu.usage_percent
             << ",\"iowait_percent\":" << cpu.iowait_percent
             << ",\"user\":" << cpu.user
             << ",\"nice\":" << cpu.nice
             << ",\"system\":" << cpu.system
             << ",\"idle\":" << cpu.idle
             << ",\"iowait\":" << cpu.iowait
             << ",\"irq\":" << cpu.irq
             << ",\"softirq\":" << cpu.softirq;
        break;
    }
    case MetricType::Memory: {
        const MemoryMetrics& memory = std::get<MemoryMetrics>(metric.value);
        json << ",\"total_kb\":" << memory.total_kb
             << ",\"available_kb\":" << memory.available_kb
             << ",\"free_kb\":" << memory.free_kb;
        break;
    }
    case MetricType::Disk: {
        const auto& disks = std::get<std::vector<DiskMetrics>>(metric.value);
        json << ",\"devices\":[";
        for (std::size_t index = 0; index < disks.size(); ++index) {
            const DiskMetrics& disk = disks[index];
            if (index != 0) {
                json << ',';
            }
            json << "{\"device\":\"" << json_escape(disk.device)
                 << "\",\"read_operations\":" << disk.read_operations
                 << ",\"write_operations\":" << disk.write_operations
                 << ",\"read_bytes\":" << disk.read_bytes
                 << ",\"write_bytes\":" << disk.write_bytes << '}';
        }
        json << ']';
        break;
    }
    case MetricType::Network: {
        const auto& networks = std::get<std::vector<NetworkInterfaceMetrics>>(metric.value);
        json << ",\"interfaces\":[";
        for (std::size_t index = 0; index < networks.size(); ++index) {
            const NetworkInterfaceMetrics& network = networks[index];
            if (index != 0) {
                json << ',';
            }
            json << "{\"name\":\"" << json_escape(network.interface_name)
                 << "\",\"rx_bytes\":" << network.rx_bytes
                 << ",\"tx_bytes\":" << network.tx_bytes
                 << ",\"rx_packets\":" << network.rx_packets
                 << ",\"tx_packets\":" << network.tx_packets << '}';
        }
        json << ']';
        break;
    }
    case MetricType::Process: {
        const ProcessMetrics& process = std::get<ProcessMetrics>(metric.value);
        json << ",\"pid\":" << process.pid
             << ",\"cpu_time_ticks\":" << process.cpu_time_ticks
             << ",\"cpu_time_seconds\":" << process.cpu_time_seconds
             << ",\"rss_kb\":" << process.rss_kb
             << ",\"thread_count\":" << process.thread_count;
        break;
    }
    case MetricType::SchedulerStats: {
        const SchedulerStats& scheduler = std::get<SchedulerStats>(metric.value);
        json << ",\"cpu\":" << scheduler.cpu
             << ",\"context_switch_count\":"
             << scheduler.context_switch_count;
        break;
    }
    case MetricType::SchedulerLatency: {
        const auto& latency = std::get<SchedulerLatencyStats>(metric.value);
        json << ",\"latency_kind\":\"wakeup_to_run\"";
        append_latency(json,latency);
        const auto& diag = latency.diagnostics;
        json << ",\"diagnostics_cumulative\":{\"duplicate\":" << diag.duplicate
             << ",\"update_failed\":" << diag.update_failed
             << ",\"map_full\":" << diag.map_full
             << ",\"unmatched\":" << diag.unmatched
             << ",\"invalid_latency\":" << diag.invalid_latency
             << ",\"exit_cleanup\":" << diag.exit_cleanup
             << ",\"rotation_drop\":" << diag.rotation_drop
             << ",\"running_wakeup\":" << diag.running_wakeup << '}';
        break;
    }
    case MetricType::TcpRetransmitStats: {
        const TcpRetransmitStats& tcp =
            std::get<TcpRetransmitStats>(metric.value);
        json << ",\"cpu\":" << tcp.cpu
             << ",\"retransmit_count\":" << tcp.retransmit_count
             << ",\"retransmit_total\":" << tcp.cumulative.retransmit
             << ",\"reset_sent_total\":" << tcp.cumulative.reset_sent
             << ",\"reset_received_total\":" << tcp.cumulative.reset_received
             << ",\"reset_sent_count\":" << tcp.rates.count.reset_sent
             << ",\"reset_received_count\":" << tcp.rates.count.reset_received
             << ",\"reset_available\":" << (tcp.reset_available ? "true" : "false")
             << ",\"rate_valid\":" << (tcp.rates.retransmit_rate ? "true" : "false")
             << ",\"rate_reason\":\"" << tcp.rates.reason << "\""
             << ",\"elapsed_seconds\":" << tcp.rates.elapsed_seconds
             << ",\"rate_unit\":\"events/s\",\"retransmit_rate\":";
        if(tcp.rates.retransmit_rate) json << *tcp.rates.retransmit_rate; else json << "null";
        json << ",\"reset_event_rate\":";
        if(tcp.reset_available && tcp.rates.reset_event_rate) json << *tcp.rates.reset_event_rate;
        else json << "null";
        break;
    }
    case MetricType::BlockIOStats: {
        const BlockIOStats& block_io = std::get<BlockIOStats>(metric.value);
        json << ",\"io_count\":" << block_io.io_count
             << ",\"association\":\"request_pointer_first_issue_to_final_complete\""
             << ",\"latency_kind\":\"block_first_issue_to_final_complete\""
             << ",\"quality_ok\":" << (block_io.quality_ok ? "true" : "false");
        append_latency(json,block_io);
        json << ",\"avg_latency_us\":";
        if(block_io.avg_us) json << *block_io.avg_us; else json << "null";
        json << ",\"max_latency_us\":";
        if(block_io.max_us) json << *block_io.max_us; else json << "null";
        json << ",\"diagnostics_cumulative\":{";
        bool first=true;
#define JSON_BLOCK(name) if(!first) json << ','; first=false; json << "\"" #name "\":" << block_io.diagnostics.name;
        BLOCK_DIAGNOSTIC_FIELDS(JSON_BLOCK)
#undef JSON_BLOCK
        json << '}';
        break;
    }
    }

    json << '}';
    return json.str();
}
} // namespace

// 保存目标地址和端口。延迟到首次发布非空批次时才尝试建立连接。
TcpMetricPublisher::TcpMetricPublisher(std::string server_host, std::uint16_t server_port)
    : server_host_(std::move(server_host))
    , server_port_(server_port)
{
}

// 对象销毁时关闭它所拥有的连接。
TcpMetricPublisher::~TcpMetricPublisher()
{
    close_connection();
}

// 将一个批次拼成逐行 JSON 并写入 TCP。连接或发送失败会关闭当前 fd，由下一批重新尝试。
bool TcpMetricPublisher::publish(const std::vector<Metric>& metrics)
{
    // 先在用户态组包，再进行一次连接和尽可能完整的发送。
    std::string payload;
    for (const Metric& metric : metrics) {
        payload += metric_to_json(metric);
        payload += '\n';
    }

    if (payload.empty()) {
        return true;
    }

    if (!connect_if_needed() || !send_all(payload)) {
        close_connection();
        return false;
    }
    return true;
}

// 复用已有连接，或依次尝试 getaddrinfo 返回的地址候选项。
bool TcpMetricPublisher::connect_if_needed()
{
    // 已有连接直接复用
    if (socket_fd_ != -1) {
        return true;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* addresses = nullptr;
    const std::string port = std::to_string(server_port_);
    if (getaddrinfo(server_host_.c_str(), port.c_str(), &hints, &addresses) != 0) {
        ++tcp_connect_failed_count_;
        return false;
    }

    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
        const int fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd == -1 || !set_nonblocking(fd)) {
            if (fd != -1) {
                close(fd);
            }
            continue;
        }

        const int connect_result = connect(fd, address->ai_addr, address->ai_addrlen);
        //立即连接成功        
        if (connect_result == 0) {
            socket_fd_ = fd;
            break;
        }
        //连接进行中，需等待
        if (connect_result == -1 && errno == EINPROGRESS &&
            wait_for_socket_event(fd, POLLOUT, socket_timeout_ms)) {
            // 可写就绪后再读取 SO_ERROR；值为 0 才把这个 fd 保存为已连接。
            int socket_error = 0;
            socklen_t error_size = sizeof(socket_error);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) == 0 &&
                socket_error == 0) {
                socket_fd_ = fd;
                break;
            }
        }
        close(fd);
    }

    // 释放地址候选链表，socket_fd_ 仅保存已成功连接的候选 fd。
    freeaddrinfo(addresses);
    if (socket_fd_ == -1) {
        ++tcp_connect_failed_count_;
    }
    return socket_fd_ != -1;
}

// 处理短写与暂不可写，累积到整个缓冲区都已写入 socket。
bool TcpMetricPublisher::send_all(const std::string& data)
{
    std::size_t sent = 0;
    // 保存本次等待或发送的截止时刻，重试时只使用剩余时间。
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(socket_timeout_ms);
    while (sent < data.size()) {
        const ssize_t result = send(socket_fd_,
                                    data.data() + sent,
                                    data.size() - sent,
                                    MSG_NOSIGNAL);
        // send 返回本次写入 socket 的字节数。下次从 sent 处继续。
        if (result > 0) {
            sent += static_cast<std::size_t>(result);
            continue;
        }
        if (result == -1 && errno == EINTR) {
            continue;
        }
        if (result == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const auto now = std::chrono::steady_clock::now();
            if (now < deadline) {
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - now);
                const int remaining_ms = static_cast<int>(
                    std::max<std::int64_t>(1, remaining.count()));
                if (wait_for_socket_event(socket_fd_, POLLOUT, remaining_ms)) {
                    continue;
                }
            }
        }
        ++tcp_send_failed_count_;
        return false;
    }
    return true;
}

// 读取累计失败的连接尝试数。一次尝试中所有候选地址都失败，只在这一批记一次。
std::size_t TcpMetricPublisher::tcp_connect_failed_count() const
{
    return tcp_connect_failed_count_;
}

// 读取累计失败的发送批次数，由 send_all 的失败出口递增。
std::size_t TcpMetricPublisher::tcp_send_failed_count() const
{
    return tcp_send_failed_count_;
}

// 释放 socket 并把句柄重置为 -1，下一批消息据此重新建立连接。
void TcpMetricPublisher::close_connection()
{
    // 发送或连接失败时丢弃旧 fd，避免复用已断开的连接。
    if (socket_fd_ != -1) {
        close(socket_fd_);
        socket_fd_ = -1;
    }
}
