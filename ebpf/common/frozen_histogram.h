/*
 * 用户态双槽直方图读取器：预留所有 CPU，切换 epoch，释放预留，再读并清旧槽。
 * pending 保存尚未完成读取/清零的旧槽，失败后下次继续处理同一槽。
 */
#pragma once
#include "ebpf/common/latency_distribution.h"
#include <linux/bpf.h>
#include <cerrno>
#include <time.h>
// 当前0.5.0包的bpf.h与sysroot UAPI不完全匹配，沿用已有加载器的稳定C ABI声明。
extern "C" int bpf_map_lookup_elem(int, const void*, void*);
extern "C" int bpf_map_update_elem(int, const void*, const void*, __u64);
extern "C" int bpf_map_delete_elem(int, const void*);

// 读取源端单调时钟，单位纳秒，与 BPF 时间戳同口径。
inline std::uint64_t metric_monotonic_ns() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<std::uint64_t>(time.tv_sec) * 1000000000ULL + time.tv_nsec;
}
// 复用第二轮协议：预留所有CPU→换代→释放→读取/清空不再有写者的旧槽。
class FrozenHistogram {
public:
    // 借用三个 Map 的 fd，并启用第一代写槽。初始化失败返回 false。
    bool init(int epoch_fd, int hist_fd, int busy_fd, std::size_t cpus) {
        // 保存三个 Map fd 与 possible CPU 槽数，首次使用第 1 代（槽 1）。
        epoch_fd_ = epoch_fd;
        hist_fd_ = hist_fd;
        busy_fd_ = busy_fd;
        cpus_ = cpus;
        epoch_ = 1;
        pending_ = false;

        if (epoch_fd < 0 || hist_fd < 0 || busy_fd < 0 || cpus == 0 || cpus > 4096) {
            return false;
        }
        const std::uint32_t epoch_key = 0;
        if (bpf_map_update_elem(epoch_fd_, &epoch_key, &epoch_, BPF_ANY) != 0) {
            return false;
        }
        active_start_ = metric_monotonic_ns();
        return true;
    }
    // 汇总并清零一个冻结窗口。读或清零失败时，下次继续处理旧槽。
    bool read(LatencyDistribution& out) {
        // 上次读或清零失败时，继续处理同一个旧槽。
        if (!pending_ && !freezeActiveSlot()) {
            return false;
        }

        std::vector<wake_histogram> values(cpus_);
        std::vector<wake_histogram> zeros(cpus_);
        if (bpf_map_lookup_elem(hist_fd_, &frozen_slot_, values.data()) != 0) {
            ++errors;
            return false;
        }
        const bool valid = summarize_histogram(values, out);
        if (bpf_map_update_elem(hist_fd_, &frozen_slot_, zeros.data(), BPF_ANY) != 0) {
            ++errors;
            return false;
        }
        pending_ = false;
        if (!valid) {
            ++errors;
        }
        return valid;
    }
    // 冻结窗口的起止时间，单位为板端单调时钟纳秒。
    std::uint64_t start_ns{0};
    std::uint64_t end_ns{0};
    // 累计 Map 操作或直方图校验错误。
    std::size_t errors{0};
private:
    // 预留所有 CPU 后才能换代。换代成功后释放预留，让 BPF 写入新槽。
    bool freezeActiveSlot() {
        // 本轮拿到预留的 CPU，失败时按此列表释放。
        std::vector<std::uint32_t> reserved_cpus;
        const std::uint32_t busy_value = 1;
        const unsigned int max_attempts = 8;

        for (unsigned int attempt = 0; attempt < max_attempts; ++attempt) {
            for (std::uint32_t cpu = 0; cpu < cpus_; ++cpu) {
                if (bpf_map_update_elem(busy_fd_, &cpu, &busy_value, BPF_NOEXIST) != 0) {
                    if (errno != EEXIST) {
                        ++errors;
                    }
                    break;
                }
                reserved_cpus.push_back(cpu);
            }
            if (reserved_cpus.size() == cpus_) {
                break;
            }
            // 本轮没有取齐，下一轮从 CPU 0 重新尝试。
            for (std::uint32_t cpu : reserved_cpus) {
                bpf_map_delete_elem(busy_fd_, &cpu);
            }
            reserved_cpus.clear();
        }
        if (reserved_cpus.size() != cpus_) {
            return false;
        }

        const std::uint32_t epoch_key = 0;
        const std::uint64_t next_epoch = epoch_ + 1;
        if (bpf_map_update_elem(epoch_fd_, &epoch_key, &next_epoch, BPF_ANY) != 0) {
            ++errors;
            for (std::uint32_t cpu : reserved_cpus) {
                bpf_map_delete_elem(busy_fd_, &cpu);
            }
            return false;
        }

        // 在放开预留之前记下旧槽，新事件随后写入下一代的槽位。
        frozen_slot_ = epoch_ & 1;
        start_ns = active_start_;
        end_ns = metric_monotonic_ns();
        epoch_ = next_epoch;
        active_start_ = end_ns;
        pending_ = true;
        for (std::uint32_t cpu : reserved_cpus) {
            if (bpf_map_delete_elem(busy_fd_, &cpu) != 0) {
                ++errors;
            }
        }
        return true;
    }

    // 三个 fd 分别对应代次、直方图和 CPU 预留 Map，由 BPF object 持有。
    int epoch_fd_{-1};
    int hist_fd_{-1};
    int busy_fd_{-1};
    std::size_t cpus_{0};
    // 最低位决定当前写槽，active_start_ 记录该槽的开始时间（纳秒）。
    std::uint64_t epoch_{1};
    std::uint64_t active_start_{0};
    // pending_ 为 true 时该旧槽待处理，暂不切代。
    std::uint32_t frozen_slot_{0};
    bool pending_{false};
};
