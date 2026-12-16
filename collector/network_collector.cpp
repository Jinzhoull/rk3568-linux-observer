/*
 * 跳过 /proc/net/dev 的两行标题，按冒号分离接口名并解析 RX/TX 字段。
 */
#include "collector/network_collector.h"

#include <fstream>
#include <sstream>
#include <string>
#include <utility>

namespace
{
// 去除接口名两侧的空白；/proc/net/dev 的冒号前通常带有空格。
std::string trim(const std::string& value)
{
    const std::size_t first = value.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return {};
    }

    const std::size_t last = value.find_last_not_of(" \t");
    return value.substr(first, last - first + 1);
}
} // namespace

// 扫描 /proc/net/dev，读到 EOF 时替换接口列表。收发字段是累计计数，接口无活动时也可出现零值。
void NetworkCollector::collect()
{
    // 每个接口一行，冒号左侧是名称，右侧依次为接收和发送统计字段。
    std::ifstream netdev_file("/proc/net/dev");
    std::vector<NetworkInterfaceMetrics> sample;
    std::string line;

    while (std::getline(netdev_file, line)) {
        const std::size_t separator = line.find(':');
        if (separator == std::string::npos) {
            continue;
        }

        NetworkInterfaceMetrics metrics;
        metrics.interface_name = trim(line.substr(0, separator));

        std::istringstream line_stream(line.substr(separator + 1));
        // 这些临时变量接住不对外上报的列，保证后续 TX 字节数和包数在正确位置。
        unsigned long long receive_errors = 0;
        unsigned long long receive_dropped = 0;
        unsigned long long receive_fifo = 0;
        unsigned long long receive_frame = 0;
        unsigned long long receive_compressed = 0;
        unsigned long long receive_multicast = 0;
        unsigned long long transmit_errors = 0;
        unsigned long long transmit_dropped = 0;
        unsigned long long transmit_fifo = 0;
        unsigned long long transmit_collisions = 0;
        unsigned long long transmit_carrier = 0;
        unsigned long long transmit_compressed = 0;

        line_stream >> metrics.rx_bytes >> metrics.rx_packets >> receive_errors >>
            receive_dropped >> receive_fifo >> receive_frame >> receive_compressed >>
            receive_multicast >> metrics.tx_bytes >> metrics.tx_packets >>
            transmit_errors >> transmit_dropped >> transmit_fifo >>
            transmit_collisions >> transmit_carrier >> transmit_compressed;

        if (!line_stream.fail() && !metrics.interface_name.empty()) {
            sample.push_back(metrics);
        }
    }

    if (!netdev_file.eof()) {
        valid_ = false;
        return;
    }

    metrics_ = std::move(sample);
    valid_ = true;
}

// 借用最新接口快照，接口按文件中的顺序保存。
const std::vector<NetworkInterfaceMetrics>& NetworkCollector::metrics() const
{
    return metrics_;
}

// 最近一次扫描正常到达 EOF 时返回 true，供 Manager 设置消息的 available 标志。
bool NetworkCollector::is_valid() const
{
    return valid_;
}
