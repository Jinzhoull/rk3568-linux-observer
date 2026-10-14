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
                              Ubuntu Dashboard / metric_receiver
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

以下路径和 `192.168.x.x` 均为占位示例，执行前替换为自己的工具链、内核及 Ubuntu 接收端地址。

```bash
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=common/toolchain.cmake \
  -DRK3568_TOOLCHAIN_ROOT=/path/to/aarch64-toolchain \
  -DRK3568_KERNEL_SOURCE=/path/to/linux-5.10.160 \
  -DRK3568_KERNEL_OUTPUT=/path/to/linux-5.10.160-prepare \
  -DRK3568_ARM64_BPF_DEPS_ROOT=/path/to/arm64-bpf-deps \
  -DLINUX_OBSERVER_TCP_SERVER_HOST=192.168.x.x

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
# 替换为自己的板卡账号、地址与部署目录；不需要预先配置 SSH 别名。
export RK3568_HOST='user@192.168.x.x'
export TARGET_APP_DIR='/path/to/apps/linux_observer'
ssh "$RK3568_HOST" "mkdir -p '$TARGET_APP_DIR'"
scp build/observer \
    build/sched_switch.bpf.o \
    build/tcp_retransmit.bpf.o \
    build/block_io.bpf.o \
    "$RK3568_HOST:$TARGET_APP_DIR/"
```

以具备 BPF 加载权限的用户运行：

```bash
ssh "$RK3568_HOST"
cd /path/to/apps/linux_observer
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

## Dashboard与诊断功能

系统由两个部分组成：

1. **RK3568 Observer**：负责系统指标采集、eBPF 内核诊断统计与 TCP 上传。
2. **PC Dashboard**：负责指标展示、状态分析和固定规则诊断，使用 PyQt5 + pyqtgraph，在 Ubuntu 虚拟机桌面直接显示 GUI。

```text
RK3568 Observer (TCP Client)
           ↓
    TCP JSON newline
           ↓
PyQt5 Dashboard (TCP Server, 0.0.0.0:5000)
           ↓
     Diagnosis Engine
```

Dashboard 主动监听并等待 Observer 连接；一个独立接收线程处理 `accept/recv`，通过 Qt 信号把完整 Metric 送给 GUI 线程。断线后自动重新等待连接；窗口关闭时回收线程和 socket。它使用已有 JSON 协议，不需要调整 RK3568 采集或发送逻辑。

在 Ubuntu **桌面终端**中安装依赖并运行（这组依赖适用于 Python 3.8–3.11）：

```bash
cd linux_observer
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install 'pip>=23,<25'
python3 -m pip install -r dashboard/requirements.txt
python3 dashboard/main.py
```

如果 PyQt5 报 `xcb` 插件无法加载，并提示缺少 `libxcb-xinerama.so.0`，桌面系统需补齐 `libxcb-xinerama0`（通常可执行 `sudo apt-get install libxcb-xinerama0`）。没有 sudo 权限时，可在已激活的虚拟环境内解包运行库；Dashboard 入口会自动加载这份副本：

```bash
mkdir -p "$VIRTUAL_ENV/qt-runtime"
(
  cd "$VIRTUAL_ENV/qt-runtime"
  apt-get download libxcb-xinerama0
  dpkg-deb -x libxcb-xinerama0_*.deb .
)
python3 dashboard/main.py
```

此方式使用当前 Ubuntu 软件源中的匹配包，不改动系统库或 SDK。

启动前停止旧的 `metric_receiver`，它与 Dashboard 不能同时占用 5000 端口。确保 Observer 的接收地址指向 Ubuntu 虚拟机可被板卡访问的 IP（示例占位符 `192.168.x.x`，执行前替换），并允许板卡访问 TCP 5000。随后在 RK3568 上执行：

```bash
cd /path/to/apps/linux_observer
./observer
```

窗口显示 CPU 当前利用率和最近 60 秒曲线、Memory 的 total/available/usage、CPU0..CPU3 的 context switch count、TCP 重传总计、Block IO 的次数/平均延迟/最大延迟，以及 NORMAL/WARNING 诊断结果。内存 usage 使用 `total - available`；所有 eBPF 数值都是 Observer 上传的最近周期值，无需再次差分。Disk/Network/Process 同样支持解析并保存最近的 Python Metric 对象，当前展示版不增加其独立面板。

固定诊断规则（没有 AI 或外部服务）：

| 条件 | 问题 | 原因 | 建议 |
| --- | --- | --- | --- |
| CPU > 90%，且全 CPU context switch 超过近期基线 2 倍并 > 1000 次/周期 | CPU竞争异常 | CPU占用高且任务切换频繁 | 检查高频线程或者任务竞争 |
| `avg_latency_us > 10000` | 存储延迟异常 | IO响应时间过高 | 检查存储压力 |
| 全 CPU `retransmit_count > 5` | 网络质量异常 | TCP重传次数超过周期阈值 | 检查网络链路 |

Scheduler 基线采用最近 10 个历史周期的均值，至少需要 3 个历史周期；当前周期不加入自己的比较基线。阈值集中在 `dashboard/diagnosis_rules.py` 中。Scheduler/TCP 的 `cpu=-1` 为全 CPU 总计，不再与各 CPU 重复累加。同一时刻可显示多项异常。

无规则命中时显示 NORMAL；数据完整且基线就绪时显示“系统运行正常”。未连接、无效或超过 5 秒未更新的数据明确显示等待/过期，不将旧数值继续用于诊断。CPU 曲线使用 PC 单调时钟记录本地到达时间，不依赖两端系统时间同步。

GUI 不依赖 VSCode。无桌面 DISPLAY 的 SSH 终端不能直接显示窗口；应从 Ubuntu 桌面会话启动。开发测试可设置 `QT_QPA_PLATFORM=offscreen`，仅用于自动化测试而非桌面展示。

PC 端回归测试（真实 localhost TCP socket + Qt 无显示窗口，覆盖解析、规则、半包、重连和退出）：

```bash
QT_QPA_PLATFORM=offscreen python3 -m unittest discover -s dashboard/tests -v
```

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

## Real Workload Validation

项目使用真实 RK3568 AI 视频业务 `ai_stream_demo` 验证监控效果：既有 YOLOv5n 320×320 INT8 模型，经 MPP/RGA/RKNN 完成 RTSP 视频处理、AI 检测和 RTMP 输出。分别测量空闲、默认单路及现有四路 Mosaic 配置，每个场景约 60 秒，没有修改业务代码或默认单路参数。

| 场景 | 整机 CPU 平均 | 系统内存使用平均 | 全 CPU context switch / 周期 |
| --- | ---: | ---: | ---: |
| Idle | 0.146% | 207.95 MiB | 202 |
| Single stream | 6.847% | 235.04 MiB | 788 |
| Four stream Mosaic | 31.30% | 315.69 MiB | 2655 |

Scheduler 随负载从约 **202 → 2655 次/周期**，四路 RX 流量约为单路的 3.94 倍。上述 CPU 是四核整机使用率，内存是 `MemTotal - MemAvailable`，不是 Observer 自身资源占用。

四路运行期间停止 Dashboard 10 秒，Observer 与 AI 持续运行；新 Dashboard 监听后约 0.44 秒恢复接收。当前固定规则在本次负载下未命中 WARNING，测试结论不包含未触发的真实故障告警或长期稳定性保证。

详见 [AI 业务测试总报告](docs/AI_Workload_Test_Report.md)、[空闲基线](docs/test_ai_baseline.md)、[单路测试](docs/test_ai_single_stream.md)、[四路测试](docs/test_ai_multi_stream.md) 和 [断连恢复](docs/test_dashboard_recovery.md)。公开报告保留实测数值与限制；含本机路径、连接信息的原始日志、截图及临时采样数据已移出仓库本地归档。

## eBPF 兼容性

当前 BPF object 针对 RK3568 Linux 5.10.160 的固定 tracepoint ABI 构建。更换内核后，应检查 tracepoint format，并使用匹配的新内核 headers 重新编译。详见 [eBPF 环境文档](docs/ebpf_environment.md)。

## License

本项目采用 MIT License，详见 [LICENSE](LICENSE)。
