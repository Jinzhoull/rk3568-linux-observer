/*
 * 加载并挂载 Block raw tracepoint 程序，周期读取直方图与诊断计数。
 * 本周期诊断计数相较上次是否增长，用于设置 quality_ok 并封装 Metric。
 */
#include "ebpf/block/block_io_bpf.h"
#include <bpf/libbpf.h>
#include <sys/resource.h>
#include <stdexcept>
#include <utility>

BlockIOBpf::~BlockIOBpf() { cleanup(); }
// 提高 memlock 限额，打开/加载 ELF，找到 Map 并逐个挂载程序。
void BlockIOBpf::start(const std::string& path) {
    if(object_) throw std::logic_error("Block module already started");
    rlimit limit{RLIM_INFINITY,RLIM_INFINITY};
    if(setrlimit(RLIMIT_MEMLOCK,&limit)) throw std::runtime_error("Block memlock failed");
    object_=bpf_object__open_file(path.c_str(),nullptr);
    if(!object_ || libbpf_get_error(object_)) { object_=nullptr; throw std::runtime_error("Block object open failed"); }
    if(bpf_object__load(object_)) { cleanup(); throw std::runtime_error("Block object load failed"); }
    const int possible=libbpf_num_possible_cpus();
    if(possible<=0 || possible>4096) { cleanup(); throw std::runtime_error("Invalid possible CPUs"); }
    cpus_=possible;
    diagnostics_fd_=bpf_object__find_map_fd_by_name(object_,"block_diag");
    if(diagnostics_fd_<0 || !histogram_.init(
        bpf_object__find_map_fd_by_name(object_,"block_epoch"),
        bpf_object__find_map_fd_by_name(object_,"block_hist"),
        bpf_object__find_map_fd_by_name(object_,"block_busy"),cpus_)) {
        cleanup(); throw std::runtime_error("Block histogram init failed");
    }
    // 先挂完成/重排队/合并，再挂issue，减少启动期间产生无法消费的开始记录。
    const char* names[]={"handle_block_rq_complete","handle_block_rq_requeue","handle_block_rq_merge","handle_block_rq_issue"};
    const char* events[]={"block_rq_complete","block_rq_requeue","block_rq_merge","block_rq_issue"};
    for(std::size_t i=0;i<links_.size();++i) {
        auto* program=bpf_object__find_program_by_name(object_,names[i]);
        if(!program) { cleanup(); throw std::runtime_error("Missing Block raw tracepoint program"); }
        auto* link=bpf_program__attach_raw_tracepoint(program,events[i]);
        if(!link || libbpf_get_error(link)) {
            cleanup(); throw std::runtime_error(std::string("Block raw attach failed: ")+events[i]);
        }
        links_[i]=link;
    }
}
// 读取所有 CPU 的累计诊断值，按字段相加写入 result。
bool BlockIOBpf::read_diagnostics(BlockIODiagnosticStats& result) {
    std::vector<block_diagnostics> values(cpus_);
    const std::uint32_t zero=0;
    if(diagnostics_fd_<0 || bpf_map_lookup_elem(diagnostics_fd_,&zero,values.data())) { ++errors_; return false; }
    result={};
    for(const auto& value:values) {
#define ADD_BLOCK(name) result.name += value.name;
        BLOCK_DIAGNOSTIC_FIELDS(ADD_BLOCK)
#undef ADD_BLOCK
    }
    return true;
}
// 读取一个冻结窗口，补充诊断质量和兼容字段，然后将结果放入 Metric 队列。
bool BlockIOBpf::collect() {
    BlockIOStats stats;
    bool available=histogram_.read(stats);
    if(available) {
        available=read_diagnostics(stats.diagnostics);
        stats.io_count=stats.sample_count;
        stats.avg_latency_us=stats.avg_us.value_or(0);
        stats.max_latency_us=stats.max_us.value_or(0);
        const auto& d=stats.diagnostics;
        const auto& p=previous_diagnostics_;
        // 下列累计诊断字段本周期均未增加时，quality_ok 为 true。
        stats.quality_ok=(d.block_unmatched_complete_count==p.block_unmatched_complete_count &&
            d.block_start_map_update_fail_count==p.block_start_map_update_fail_count &&
            d.read_failed==p.read_failed && d.stale==p.stale && d.rotation_drop==p.rotation_drop &&
            d.error_complete==p.error_complete);
        previous_diagnostics_=d;
    }
    Metric metric{MetricType::BlockIOStats,stats,available,std::chrono::system_clock::now(),
                  histogram_.start_ns,histogram_.end_ns};
    if(metric_queue_.push(std::move(metric))==PushResult::DroppedFull) ++dropped_;
    return available;
}
// 逆序销毁挂载 link，再关闭 BPF object 并重置保存的 fd。
void BlockIOBpf::cleanup() {
    for(auto it=links_.rbegin();it!=links_.rend();++it) {
        if(*it) bpf_link__destroy(*it);
        *it=nullptr;
    }
    if(object_) bpf_object__close(object_);
    object_=nullptr; diagnostics_fd_=-1;
}
