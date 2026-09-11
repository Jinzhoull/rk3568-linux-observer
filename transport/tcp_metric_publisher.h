#pragma once

#include "transport/metric_publisher.h"

#include <cstddef>
#include <cstdint>
#include <string>

class TcpMetricPublisher : public MetricPublisher
{
public:
    TcpMetricPublisher(std::string server_host, std::uint16_t server_port);
    ~TcpMetricPublisher() override;

    TcpMetricPublisher(const TcpMetricPublisher&) = delete;
    TcpMetricPublisher& operator=(const TcpMetricPublisher&) = delete;

    bool publish(const std::vector<Metric>& metrics) override;

    std::size_t tcp_connect_failed_count() const;
    std::size_t tcp_send_failed_count() const;

private:
    bool connect_if_needed();
    bool send_all(const std::string& data);
    void close_connection();

    std::string server_host_;
    std::uint16_t server_port_;
    int socket_fd_{-1};
    std::size_t tcp_connect_failed_count_{0};
    std::size_t tcp_send_failed_count_{0};
};
