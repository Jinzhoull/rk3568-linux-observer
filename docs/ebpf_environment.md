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
- TCP retransmission：在 `tcp_retransmit_skb` tracepoint 中按 CPU 累计 TCP 重传次数。
- Block IO latency：关联 `block_rq_issue` 与 `block_rq_complete`，统计周期 IO 数、平均延迟和最大延迟。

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
5. EventLoop 每秒读取 map，计算周期差值并生成 Metric。

本项目明确不使用：

- CO-RE
- BTF
- `vmlinux.h`
- skeleton 自动生成

## tracepoint 兼容性

eBPF 程序使用 RK3568 Linux 5.10.160 的固定 tracepoint 上下文布局。升级或替换内核后，必须重新检查目标系统中的格式：

```bash
cat /sys/kernel/debug/tracing/events/sched/sched_switch/format
cat /sys/kernel/debug/tracing/events/tcp/tcp_retransmit_skb/format
cat /sys/kernel/debug/tracing/events/block/block_rq_issue/format
cat /sys/kernel/debug/tracing/events/block/block_rq_complete/format
```

确认字段布局一致后，使用新内核的 prepared headers 重新编译 BPF object。

## 当前限制

- BPF object 与 RK3568 Linux 5.10.160 的内核头文件及 tracepoint ABI 绑定，不具备 CO-RE 的跨内核可移植性。
- Scheduler 当前只统计上下文切换次数，不计算调度延迟或 wakeup 匹配。
- TCP 当前只统计重传次数，不分析连接级延迟或上传原始事件。
- Block IO 使用 `dev + sector` 关联 issue/complete；请求合并、拆分或字段变化可能产生 unmatched complete，代码保留了诊断计数。
- eBPF 程序加载通常需要 root 或目标内核允许的相应 capability。
