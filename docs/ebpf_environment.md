# RK3568 eBPF 开发环境

本文档记录 `linux_observer` 当前采用的 eBPF 开发与部署方案。目标设备为 RK3568，内核版本为 Linux 5.10.160。

## RK3568 内核能力

项目已在 RK3568 Linux 5.10.160 上验证以下能力：

- eBPF syscall 与 BPF map/program 加载可用。
- tracefs 可通过 `/sys/kernel/debug/tracing` 访问。
- `sched/sched_switch` tracepoint 可用。
- `tcp/tcp_retransmit_skb` tracepoint 可用。
- `block/block_rq_issue` 与 `block/block_rq_complete` tracepoint 可用。
- 目标系统不存在 `/sys/kernel/btf/vmlinux`。

具体内核配置仍应以目标板的 `/proc/config.gz` 或对应内核构建配置为准。

## 当前已完成模块

- Scheduler：在 `sched_switch` tracepoint 中按 CPU 累计上下文切换次数。
- Scheduler wakeup-to-run：TID关联唤醒/运行/退出，双缓冲PERCPU直方图，近似P50/P95/P99。
- TCP：`tcp_retransmit_skb`、`tcp_send_reset`、`tcp_receive_reset` 按CPU累计；按真实时间差分速率，RST事件不等于正常FIN或唯一连接数。
- Block IO：raw `block_rq_issue/complete/requeue/merge` 用request指针关联首次issue到最终完成；提供同窗直方图、计数、平均值和近似分位数、周期最大值。原 `dev+sector` 方式已替换，不保证历史测试同口径。

三个模块均由现有 EventLoop 的 timerfd 周期读取 BPF map，并通过 Metric Queue、Aggregator 和 TCP Publisher 上传统计指标；不会上传每一条原始内核事件。

## 开发机工具链

当前 Ubuntu 20.04.6 LTS 开发机已验证：

- clang 10.0.0，可使用 `-target bpf` 生成 eBPF ELF。
- LLVM 10.0.0。
- bpftool 5.15.178。
- libbpf 0.5.0。
- libelf 开发库与头文件。
- RK3568 aarch64 交叉编译工具链。

可使用以下命令复查环境：

```bash
clang --version
llvm-config --version
bpftool version
pkg-config --modversion libbpf
```

## 编译与加载方案

项目采用传统 libbpf 加载方式：

1. 使用与 RK3568 Linux 5.10.160 匹配的内核源码及独立 prepared output 目录提供固定内核头文件。
2. 使用 `clang -target bpf` 编译 `*.bpf.c`。
3. 使用 aarch64 交叉编译器构建 observer，并链接目标架构的 libbpf、libelf 和 zlib。
4. 用户态代码通过 libbpf 打开、加载并 attach BPF object。
5. Block用ARM64 GCC从匹配prepared headers生成request内部字段偏移（本BSP为40）；禁止主机布局、手填偏移或跨BSP复用。
6. EventLoop每秒读取map：Scheduler切换次数/TCP累计计数差分，Scheduler延迟/Block读取已冻结的双缓冲直方图，生成Metric。

本项目明确不使用：

- CO-RE
- BTF
- `vmlinux.h`
- skeleton 自动生成

## tracepoint 兼容性

eBPF 程序使用 RK3568 Linux 5.10.160 的固定 tracepoint 上下文布局。升级或替换内核后，必须重新检查目标系统中的格式：

```bash
cat /sys/kernel/debug/tracing/events/sched/sched_switch/format
cat /sys/kernel/debug/tracing/events/sched/sched_wakeup/format
cat /sys/kernel/debug/tracing/events/sched/sched_wakeup_new/format
cat /sys/kernel/debug/tracing/events/sched/sched_process_exit/format
cat /sys/kernel/debug/tracing/events/tcp/tcp_retransmit_skb/format
cat /sys/kernel/debug/tracing/events/tcp/tcp_send_reset/format
cat /sys/kernel/debug/tracing/events/tcp/tcp_receive_reset/format
cat /sys/kernel/debug/tracing/events/block/block_rq_issue/format
cat /sys/kernel/debug/tracing/events/block/block_rq_complete/format
```

普通Block format不含request指针，因此还必须查匹配BSP的`include/trace/events/block.h`中`TP_PROTO`：issue/requeue/merge=(q,rq)，complete=(rq,error,nr_bytes)。`block/blk-core.c`在递减`__data_len`前通知complete；部分完成保留开始时间。不要把普通tracepoint偏移误当raw参数。确认后使用匹配prepared headers重新构建和板端加载验证。

## 当前限制

- BPF object 与 RK3568 Linux 5.10.160 的内核头文件及 tracepoint ABI 绑定，不具备 CO-RE 的跨内核可移植性。
- Scheduler保留切换次数，新增TID关联的wakeup-to-run延迟；不能覆盖所有抢占重排队等待，不能代替应用延迟。分位数是直方图桶上界近似。
- 本轮实际内核没有启用BPF JIT、kprobes或BTF。支持传统Tracepoint；memlock提升和加载权限已在测试板root环境验证，其他用户不能直接假定可用。
- TCP 是系统级重传/RST事件速率，不分析唯一连接或连接级延迟；无数据不能当作0。本测试内核`CONFIG_NET_SCHED`关闭，未进行隔离netem丢包注入。
- Block指针关联有8192项LRU容量、30秒有效期；未完成的老记录由LRU有界回收，无法精确计数自动驱逐。最终审查确认旧未匹配主因是flush数据完成后逻辑final再次通知，现保留start直到WRITE flush逻辑最终完成，增加flush阶段延迟消费诊断，板端当前场景复测0 unmatched。原始异常计数/UNKNOWN保留，不能声称其他场景全请求无损或完整应用I/O延迟。见[最终报告](final_block_and_cpu_validation.md)。
- 当前板端与prepared `.config`核对仅编译器名字别名不同，内核release均5.10.160；其他BSP不能直接套用偏移。实测与限制见新增Block/TCP/关联诊断报告。
- eBPF 程序加载通常需要 root 或目标内核允许的相应 capability。
