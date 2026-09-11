# linux_observer

`linux_observer` 是面向 RK3568 Buildroot 设备的轻量 Linux 性能监控 Agent。它以单线程 EventLoop 周期采集 `/proc` 系统指标和 eBPF 内核统计，将统一 Metric 经过有界队列与 Aggregator 编码为换行分隔的 JSON，并通过 TCP 发送到 Ubuntu 接收端。

目标平台为 RK3568 / ARM64 / Linux 5.10.160。eBPF 使用固定 tracepoint 格式与传统 libbpf 加载方式，不依赖 CO-RE、BTF、`vmlinux.h` 或 skeleton。

## 系统架构

```text
/proc Collectors ──────────────────┐
                                   │
Linux tracepoints → eBPF maps ─────┼→ timerfd / EventLoop
                                   │           ↓
SIGINT / SIGTERM → eventfd ────────┘     BoundedQueue
                                                ↓
                                         MetricsAggregator
                                                ↓
                                      TCP Publisher (JSON)
                                                ↓
                                      Ubuntu metric_receiver
```

Collector 与 eBPF 模块均由 timerfd 每秒驱动，不创建采集线程。eventfd 用于安全退出；单个 eBPF 模块或 TCP 连接失败不会终止基础系统指标采集。

## 功能

- CPU：从 `/proc/stat` 读取 CPU 时间并用两次采样差值计算使用率。
- Memory：从 `/proc/meminfo` 采集 MemTotal、MemAvailable 和 MemFree。
- Disk：从 `/proc/diskstats` 采集读写次数与字节数。
- Network：从 `/proc/net/dev` 采集收发字节数与包数。
- Process：通过 `./observer --pid PID` 采集进程 CPU 时间、RSS 和线程数。
- Scheduler eBPF：通过 `sched/sched_switch` 与 per-CPU map 统计上下文切换次数。
- TCP retransmission eBPF：通过 `tcp/tcp_retransmit_skb` 与 per-CPU map 统计重传次数。
- Block IO latency eBPF：关联 `block/block_rq_issue` 和 `block/block_rq_complete`，统计周期 IO 次数、平均延迟和最大延迟。

## 构建依赖

开发机需提供：

- CMake 3.16 或更高版本
- 支持 C++17 的 RK3568 aarch64 GCC 工具链
- 能生成 eBPF ELF 的 clang/LLVM
- 与 RK3568 Linux 5.10.160 对应的内核源码和 prepared output 目录
- 目标 ARM64 架构的静态 libbpf、libelf 和 zlib

CMake 使用以下可配置变量，不依赖开发者个人目录：

| 变量 | 含义 |
| --- | --- |
| `RK3568_TOOLCHAIN_ROOT` | aarch64 工具链根目录 |
| `RK3568_TOOLCHAIN_PREFIX` | 编译器前缀，默认 `aarch64-rockchip1031-linux-gnu` |
| `RK3568_SYSROOT` | 目标 sysroot；默认从工具链根目录推导 |
| `RK3568_KERNEL_SOURCE` | Linux 5.10.160 内核源码目录 |
| `RK3568_KERNEL_OUTPUT` | 已执行内核 prepare 的独立输出目录 |
| `RK3568_ARM64_BPF_DEPS_ROOT` | ARM64 libbpf/libelf/zlib 开发根目录 |
| `LINUX_OBSERVER_TCP_SERVER_HOST` | Ubuntu receiver 地址，默认 `127.0.0.1` |
| `LINUX_OBSERVER_TCP_SERVER_PORT` | receiver 端口，默认 `5000` |

## RK3568 交叉编译

在项目根目录执行：

```bash
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=common/toolchain.cmake \
  -DRK3568_TOOLCHAIN_ROOT=/path/to/aarch64-toolchain \
  -DRK3568_KERNEL_SOURCE=/path/to/linux-5.10.160 \
  -DRK3568_KERNEL_OUTPUT=/path/to/linux-5.10.160-prepare \
  -DRK3568_ARM64_BPF_DEPS_ROOT=/path/to/arm64-bpf-deps \
  -DLINUX_OBSERVER_TCP_SERVER_HOST=192.168.50.10

cmake --build build -j4
```

构建生成：

```text
build/observer
build/sched_switch.bpf.o
build/tcp_retransmit.bpf.o
build/block_io.bpf.o
```

`observer` 应为 ARM aarch64 ELF，三个 `*.bpf.o` 应为 eBPF ELF。

## 部署到 RK3568

将 Agent 和 BPF objects 放在同一运行目录：

```bash
ssh rk3568 'mkdir -p /root/apps/linux_observer'
scp build/observer \
    build/sched_switch.bpf.o \
    build/tcp_retransmit.bpf.o \
    build/block_io.bpf.o \
    rk3568:/root/apps/linux_observer/
```

以具备 BPF 加载权限的用户运行：

```bash
ssh rk3568
cd /root/apps/linux_observer
./observer
```

监控指定进程时使用：

```bash
./observer --pid 1234
```

## Ubuntu receiver

`metric_receiver` 没有额外第三方依赖，可直接在 Ubuntu 上编译：

```bash
g++ -std=c++17 -O2 tools/metric_receiver.cpp -o metric_receiver
./metric_receiver 5000
```

receiver 会逐行打印 Agent 上传的 JSON。启动 Agent 前，应将 `LINUX_OBSERVER_TCP_SERVER_HOST` 配置为 Ubuntu 可被 RK3568 访问的地址。

## 性能与故障实验

Phase10 在 RK3568 上的测试结果：

| 场景 | observer CPU | VmRSS | Threads |
| --- | ---: | ---: | ---: |
| 关闭 Scheduler/TCP/Block eBPF | 0.1817% | 约 1708 KiB | 1 |
| 开启全部 eBPF | 0.2163% | 约 1708 KiB | 1 |

全部 eBPF 开启后，observer 用户态 CPU 增加约 0.0346 个百分点。该数据反映 observer 进程的观测值，不等同于对所有内核 eBPF 执行开销的完整测量。

- CPU stress：使用 `stress-ng --cpu 4 --timeout 60` 后，CPU metric 能随负载明显上升并在压力结束后回落。
- TCP 断连恢复：receiver 停止后 observer 保持运行，连接/发送失败计数增加；receiver 重启后 Agent 自动恢复发送。
- Block IO：使用 128 MiB direct I/O `dd` 测试，receiver 收到非零 `io_count`、`avg_latency_us` 和 `max_latency_us`。
- 单线程约束：测试中 Threads 保持为 1；未执行额外的长时间稳定性测试。

实际开销受内核配置、采样周期、设备负载和网络状态影响，建议在目标产品负载下重新测量。

## eBPF 兼容性

当前 BPF object 针对 RK3568 Linux 5.10.160 的固定 tracepoint ABI 构建。更换内核后，应检查 tracepoint format，并使用匹配的新内核 headers 重新编译。详见 [eBPF 环境文档](docs/ebpf_environment.md)。

## License

本项目采用 MIT License，详见 [LICENSE](LICENSE)。
