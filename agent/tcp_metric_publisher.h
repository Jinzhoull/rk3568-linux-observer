/*
 * TCP 发布器接口：延迟建立连接，批量编码 JSON，记录连接/发送失败次数。
 */
#pragma once

#include "agent/metric_publisher.h"

#include <cstddef>
#include <cstdint>
#include <string>

// 基于非阻塞 TCP 的 JSON 指标发布器。
class TcpMetricPublisher : public MetricPublisher
{
public:
    // 保存目标地址；真正的 socket 连接延迟到首次 publish。
    TcpMetricPublisher(std::string server_host, std::uint16_t server_port);
    ~TcpMetricPublisher() override;

    TcpMetricPublisher(const TcpMetricPublisher&) = delete;
    TcpMetricPublisher& operator=(const TcpMetricPublisher&) = delete;

    // 将一批 Metric 编码为换行分隔 JSON 并发送。
    bool publish(const std::vector<Metric>& metrics) override;

    // 诊断连接阶段失败次数。
    std::size_t tcp_connect_failed_count() const;
    // 诊断发送阶段失败次数。
    std::size_t tcp_send_failed_count() const;

private:
    bool connect_if_needed();
    bool send_all(const std::string& data);
    void close_connection();

    // server_host_ 可以是主机名或地址，server_port_ 为端口数值。socket_fd_ 的 -1 表示尚无可复用连接。
    std::string server_host_;
    std::uint16_t server_port_;
    int socket_fd_{-1};
    std::size_t tcp_connect_failed_count_{0};
    std::size_t tcp_send_failed_count_{0};
};
