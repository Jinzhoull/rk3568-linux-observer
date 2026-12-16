/*
 * Agent 入口：创建容量 32 的指标队列、CollectorManager、Publisher 和 EventLoop。
 * 每次定时回调依次采集 /proc、读取已启用 BPF 统计，再调用 aggregator.flush 上传。
 */
#include "agent/collector_manager.h"
#include "agent/metrics_aggregator.h"
#include "ebpf/block/block_io_bpf.h"
#include "ebpf/scheduler/scheduler_bpf.h"
#include "ebpf/tcp/tcp_retransmit_bpf.h"
#include "agent/event_loop.h"
#include "agent/metric.h"
#include "agent/bounded_queue.h"
#include "agent/tcp_metric_publisher.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace
{
// EventLoop 提供的退出 fd，-1 表示没有可写入的退出通道。
volatile sig_atomic_t stop_event_fd = -1;

// 只向 eventfd 写入 8 字节计数，唤醒主线程清理资源。
void handle_shutdown_signal(int)
{
    const int fd = static_cast<int>(stop_event_fd);
    if (fd < 0) {
        return;
    }

    const std::uint64_t value = 1;
    write(fd, &value, sizeof(value));
}

// 注册 SIGINT 和 SIGTERM 的退出处理器，失败时抛出异常。
void install_shutdown_handlers()
{
    struct sigaction action {};
    action.sa_handler = handle_shutdown_signal;
    sigemptyset(&action.sa_mask);

    if (sigaction(SIGINT, &action, nullptr) == -1 ||
        sigaction(SIGTERM, &action, nullptr) == -1) {
        throw std::runtime_error("Unable to install shutdown signal handlers");
    }
}

struct Options
{
    // 是否在基础系统指标之外采集指定进程。
    bool show_process{false};
    bool block_tcp{true}; // 专用于新增Block/TCP组合的短时开销对照。
    // 目标进程的 Linux PID，仅 show_process 为 true 时参与采集。
    pid_t pid{0};
};

// 解析命令行参数，返回是否成功解析。
bool parse_options(int argc, char* argv[], Options& options)
{
    // 无参数使用默认模式。也可单独指定 --pid PID，或用 --no-block-tcp 关闭两类 BPF 模块。
    if (argc == 1) {
        return true;
    }
    if(argc==2 && std::string(argv[1])=="--no-block-tcp") { options.block_tcp=false; return true; }

    if (argc != 3 || std::string(argv[1]) != "--pid") {
        return false;
    }

    // end 指向 strtol 停止解析的位置，用来拒绝空字符串和带额外字符的 PID。
    char* end = nullptr;
    errno = 0;
    const long parsed_pid = std::strtol(argv[2], &end, 10);
    if (errno != 0 || end == argv[2] || *end != '\0' || parsed_pid <= 0 ||
        parsed_pid > std::numeric_limits<pid_t>::max()) {
        return false;
    }

    options.show_process = true;
    options.pid = static_cast<pid_t>(parsed_pid);
    return true;
}

} // namespace

// 启动采集和上报循环，正常退出时排空队列。参数或运行错误返回 1。
int main(int argc, char* argv[])
{
    Options options;
    if (!parse_options(argc, argv, options)) {
        std::cerr << "Usage: " << argv[0] << " [--pid PID | --no-block-tcp]" << std::endl;
        return 1;
    }

    // 创建队列和采集/发送对象；这些对象均由主线程使用。
    BoundedQueue<Metric> metric_queue(32);
    CollectorManager collector_manager(metric_queue, options.pid, options.show_process);
    TcpMetricPublisher metric_publisher(LINUX_OBSERVER_TCP_SERVER_HOST,
                                        LINUX_OBSERVER_TCP_SERVER_PORT);
    MetricsAggregator aggregator(metric_queue, metric_publisher);

    try {
        EventLoop event_loop;
        SchedulerBpf scheduler_bpf(metric_queue);
        TcpRetransmitBpf tcp_retransmit_bpf(metric_queue);
        BlockIOBpf block_io_bpf(metric_queue);

        // eBPF 模块逐个尝试启动；任一模块失败只禁用该模块。
        bool scheduler_bpf_started = false;
        bool tcp_retransmit_bpf_started = false;
        bool block_io_bpf_started = false;
        try {
            scheduler_bpf.start(LINUX_OBSERVER_SCHED_BPF_OBJECT_PATH);
            scheduler_bpf_started = true;
            std::cout << "Scheduler eBPF attached to tracepoint/sched/sched_switch"
                         " + sched_wakeup/sched_wakeup_new/sched_process_exit (wakeup-to-run)"
                      << std::endl;
        } catch (const std::exception& exception) {
            std::cerr << "Scheduler eBPF disabled: " << exception.what() << std::endl;
        }
        if (options.block_tcp) {
            try {
                tcp_retransmit_bpf.start(LINUX_OBSERVER_TCP_RETRANSMIT_BPF_OBJECT_PATH);
                tcp_retransmit_bpf_started = true;
                std::cout << "TCP retransmit eBPF attached to tracepoint/tcp/tcp_retransmit_skb"
                          << std::endl;
            } catch (const std::exception& exception) {
                std::cerr << "TCP retransmit eBPF disabled: " << exception.what() << std::endl;
            }
            try {
                block_io_bpf.start(LINUX_OBSERVER_BLOCK_IO_BPF_OBJECT_PATH);
                block_io_bpf_started = true;
                std::cout << "Block IO eBPF attached to block_rq_issue/block_rq_complete"
                             " (raw request identity + partial completion + requeue/merge)"
                          << std::endl;
            } catch (const std::exception& exception) {
                std::cerr << "Block IO eBPF disabled: " << exception.what() << std::endl;
            }
        } else {
            std::cerr << "TCP retransmit eBPF disabled: disabled for Block/TCP control run\n"
                         "Block IO eBPF disabled: disabled for Block/TCP control run" << std::endl;
        }

        // 安装 handler 前先发布 eventfd，确保信号可以唤醒阻塞的 epoll_wait。
        stop_event_fd = event_loop.stop_event_fd();
        install_shutdown_handlers();

        collector_manager.prime_cpu_sample();
        event_loop.run([&]() {
            // timerfd 每次到期执行一次完整的采集→入队→聚合/发送流程。
            // timer_callback()函数内容
            collector_manager.collect();//proc指标
            if (scheduler_bpf_started) {
                scheduler_bpf.collect();
            }
            if (tcp_retransmit_bpf_started) {
                tcp_retransmit_bpf.collect();
            }
            if (block_io_bpf_started) {
                block_io_bpf.collect();
            }
            // 采集消息已全部入队，现在排空本批队列并尝试一次 TCP 发布。
            aggregator.flush();
        });

        // 收到 SIGINT/SIGTERM 后，采集已停止，发送队列里剩余的指标。
        stop_event_fd = -1;
        aggregator.flush();
        //打印各 eBPF 模块的内部统计
        if (scheduler_bpf_started) {
            std::cout << "Scheduler eBPF stats: dropped_metrics="
                      << scheduler_bpf.dropped_metric_count()
                      << ", map_read_errors=" << scheduler_bpf.map_read_error_count()
                      << std::endl;
        }
        if (tcp_retransmit_bpf_started) {
            std::cout << "TCP retransmit eBPF stats: dropped_metrics="
                      << tcp_retransmit_bpf.dropped_metric_count()
                      << ", map_read_errors=" << tcp_retransmit_bpf.map_read_error_count()
                      << std::endl;
        }
        if (block_io_bpf_started) {
            std::cout << "Block IO eBPF stats: dropped_metrics="
                      << block_io_bpf.dropped_metric_count()
                      << ", map_read_errors=" << block_io_bpf.map_read_error_count()
                      << std::endl;
            BlockIODiagnosticStats diagnostics;
            if (block_io_bpf.read_diagnostics(diagnostics)) {
                std::cout << "Block IO diagnostics: block_unmatched_complete_count="
                          << diagnostics.block_unmatched_complete_count
                          << ", block_start_map_update_fail_count="
                          << diagnostics.block_start_map_update_fail_count
                          << ", block_start_map_full_count="
                          << diagnostics.block_start_map_full_count
                          << ", issue_success_count="
                          << diagnostics.issue_success_count
                          << ", complete_lookup_success_count="
                          << diagnostics.complete_lookup_success_count
                          << ", complete_lookup_fail_count="
                          << diagnostics.complete_lookup_fail_count
                          << std::endl;
            }
        }
        std::cout << "TCP publisher stats: connect_failed="
                  << metric_publisher.tcp_connect_failed_count()
                  << ", send_failed=" << metric_publisher.tcp_send_failed_count()
                  << std::endl;
    } catch (const std::exception& exception) {
        stop_event_fd = -1;
        std::cerr << "observer failed: " << exception.what() << std::endl;
        return 1;
    }

    return 0;
}
