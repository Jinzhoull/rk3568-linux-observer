#pragma once
#include "ebpf/latency_distribution.h"
#include <linux/bpf.h>
#include <cerrno>
#include <time.h>
// 当前0.5.0包的bpf.h与sysroot UAPI不完全匹配，沿用已有加载器的稳定C ABI声明。
extern "C" int bpf_map_lookup_elem(int,const void*,void*);
extern "C" int bpf_map_update_elem(int,const void*,const void*,__u64);
extern "C" int bpf_map_delete_elem(int,const void*);

inline std::uint64_t metric_monotonic_ns() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC,&time);
    return static_cast<std::uint64_t>(time.tv_sec)*1000000000ULL+time.tv_nsec;
}
// 复用第二轮协议：预留所有CPU→换代→释放→读取/清空不再有写者的旧槽。
class FrozenHistogram {
public:
    bool init(int epoch_fd, int hist_fd, int busy_fd, std::size_t cpus) {
        epoch_fd_=epoch_fd; hist_fd_=hist_fd; busy_fd_=busy_fd; cpus_=cpus;
        epoch_=1; pending_=false;
        const std::uint32_t zero=0;
        if(epoch_fd<0 || hist_fd<0 || busy_fd<0 || !cpus || cpus>4096 ||
           bpf_map_update_elem(epoch_fd_,&zero,&epoch_,0)) return false;
        active_start_=metric_monotonic_ns(); return true;
    }
    bool read(LatencyDistribution& out) {
        const std::uint32_t zero=0, flag=1;
        if(!pending_) {
            std::vector<std::uint32_t> held;
            for(unsigned int retry=0; retry<8 && held.size()!=cpus_; ++retry) {
                for(std::uint32_t cpu=0; cpu<cpus_; ++cpu) {
                    if(bpf_map_update_elem(busy_fd_,&cpu,&flag,BPF_NOEXIST)) {
                        if(errno!=EEXIST) ++errors;
                        break;
                    }
                    held.push_back(cpu);
                }
                if(held.size()!=cpus_) { for(auto cpu:held) bpf_map_delete_elem(busy_fd_,&cpu); held.clear(); }
            }
            if(held.size()!=cpus_) return false;
            auto next=epoch_+1;
            if(bpf_map_update_elem(epoch_fd_,&zero,&next,0)) {
                ++errors; for(auto cpu:held) bpf_map_delete_elem(busy_fd_,&cpu); return false;
            }
            slot_=epoch_&1; start_ns=active_start_; end_ns=metric_monotonic_ns();
            epoch_=next; active_start_=end_ns; pending_=true;
            for(auto cpu:held) if(bpf_map_delete_elem(busy_fd_,&cpu)) ++errors;
        }
        std::vector<wake_histogram> values(cpus_), zeros(cpus_);
        if(bpf_map_lookup_elem(hist_fd_,&slot_,values.data())) { ++errors; return false; }
        const bool valid=summarize_histogram(values,out);
        if(bpf_map_update_elem(hist_fd_,&slot_,zeros.data(),0)) { ++errors; return false; }
        pending_=false;
        if(!valid) ++errors;
        return valid;
    }
    std::uint64_t start_ns{0},end_ns{0};
    std::size_t errors{0};
private:
    int epoch_fd_{-1},hist_fd_{-1},busy_fd_{-1};
    std::size_t cpus_{0};
    std::uint64_t epoch_{1},active_start_{0};
    std::uint32_t slot_{0};
    bool pending_{false};
};
