/*
 * 加载 Block 审查程序并提取审查 Map，输出请求生命周期诊断。
 */
// 临时聚合探针：只运行指定秒数，退出时输出分类和每类栈，不输出逐事件日志。
#include "tools/block_audit_shared.h"
#include <bpf/libbpf.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <chrono>
#include <sys/resource.h>
#include <unistd.h>
extern "C" int bpf_map_lookup_elem(int,const void*,void*);
extern "C" int bpf_map_get_next_key(int,const void*,void*);
static volatile sig_atomic_t stopped;
// 通知审查循环提前结束。
static void stop(int) { stopped=1; }
// 加载临时审查探针，限时采样后卸载并按原因输出聚合计数。
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    int seconds=std::atoi(argv[2]); if(seconds<1||seconds>60) return 2;
    signal(SIGINT,stop); signal(SIGTERM,stop);
    rlimit limit{RLIM_INFINITY,RLIM_INFINITY}; if(setrlimit(RLIMIT_MEMLOCK,&limit)) return 1;
    auto* object=bpf_object__open_file(argv[1],nullptr);
    if(!object||libbpf_get_error(object)) return 1;
    if(bpf_object__load(object)) { bpf_object__close(object); return 1; }
    const char* names[]={"handle_block_rq_complete","handle_block_rq_requeue","handle_block_rq_merge","handle_block_rq_issue"};
    const char* events[]={"block_rq_complete","block_rq_requeue","block_rq_merge","block_rq_issue"};
    bpf_link* links[4]={}; int result=0;
    for(unsigned i=0;i<4;i++) {
        auto* program=bpf_object__find_program_by_name(object,names[i]);
        auto* link=program ? bpf_program__attach_raw_tracepoint(program,events[i]) : nullptr;
        if(!link||libbpf_get_error(link)) { result=1; break; }
        links[i]=link;
    }
    if(!result) {
        std::puts("Block audit attached (aggregates only)"); std::fflush(stdout);
        auto end=std::chrono::steady_clock::now()+std::chrono::seconds(seconds);
        while(!stopped&&std::chrono::steady_clock::now()<end) usleep(100000);
    }
    for(auto* link:links) if(link) bpf_link__destroy(link);
    if(!result) {
        int causes=bpf_object__find_map_fd_by_name(object,"aud_causes"), stacks=bpf_object__find_map_fd_by_name(object,"aud_stacks");
        block_audit_key key{},next{}; const void* previous=nullptr; std::uint64_t total=0;
        while(!bpf_map_get_next_key(causes,previous,&next)) {
            std::uint64_t count=0, addresses[16]={};
            if(bpf_map_lookup_elem(causes,&next,&count)) { result=1; break; }
            total+=count;
            std::printf("count=%llu stack=%d completed=%u remaining=%u op=%u rq_flags=%u dev=%u:%u read_failed=%u after_final=%u\n",
                (unsigned long long)count,next.stack_id,next.completed,next.remaining,next.op,next.rq_flags,
                next.major,next.minor,next.read_failed,next.after_final);
            if(next.stack_id>=0&&!bpf_map_lookup_elem(stacks,&next.stack_id,addresses)) {
                std::printf("stack:"); for(auto address:addresses) if(address) std::printf(" %llx",(unsigned long long)address); std::puts("");
            }
            key=next; previous=&key;
        }
        std::uint32_t zero=0; std::uint64_t errors=0;
        if(bpf_map_lookup_elem(bpf_object__find_map_fd_by_name(object,"aud_errors"),&zero,&errors)) result=1;
        std::printf("unmatched_total=%llu classification_update_errors=%llu\n",(unsigned long long)total,(unsigned long long)errors);
    }
    bpf_object__close(object); return result;
}
