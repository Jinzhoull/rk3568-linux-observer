# linux_observer

`linux_observer` 是面向 RK3568 Buildroot 设备的轻量 Linux 性能监控 Agent。它以单线程 EventLoop 周期采集 `/proc` 系统指标和 eBPF 内核统计，将统一 Metric 经过有界队列与 Aggregator 编码为换行分隔的 JSON，并通过 TCP 发送到 Ubuntu 接收端。

目标平台为 RK3568 / ARM64 / Linux 5.10.160。eBPF 使用固定 tracepoint 格式与传统 libbpf 加载方式，不依赖 CO-RE、BTF、`vmlinux.h` 或 skeleton。

## 目录结构

按职责保留主要目录，Agent运行时和指标管线的小模块集中在一起，避免一两个文件单独占一个顶层目录：

```text
linux_observer/
├── agent/          # 入口、CollectorManager、EventLoop、Metric、Queue、Aggregator、TCP发布
├── collector/      # /proc系统与进程指标采集
├── ebpf/           # 内核程序、加载器与统计结构
├── dashboard/      # PC端界面、解析与规则诊断
├── common/         # 交叉编译toolchain及CMake辅助脚本
├── tools/          # 接收、验证负载和审查工具
├── tests/          # 原生C/C++测试；Dashboard测试保留在dashboard/tests
├── docs/           # 开发文档与历史实测报告
├── build/          # 本地构建和测试产物，不入Git
├── CMakeLists.txt
├── README.md
└── LICENSE
```

原 `aggregate/`、`event/`、`metric/`、`queue/`、`transport/` 的文件已移入 `agent/`，文件名不变。只调整文件位置与引用路径，业务逻辑、传输协议、构建产物名称和部署方法不变。历史文档中的旧路径保留为当时记录，以本节和当前CMake为准。

### eBPF 模块组织

按“一个诊断模块一个目录”归类，内核程序、用户态加载器和数据定义放在一起；跨模块复用的统计代码集中到 `ebpf/common/`，不再散放在 `ebpf/` 根目录。

```text
ebpf/
├── common/
│   ├── latency_shared.h          # BPF/C/C++共用的分桶与数据布局
│   ├── latency_distribution.h    # 直方图汇总、校验与近似分位数
│   └── frozen_histogram.h        # 双缓冲统计窗口读取
├── scheduler/
│   ├── sched_switch.bpf.c
│   ├── scheduler_bpf.cpp
│   ├── scheduler_bpf.h
│   ├── scheduler_stats.h
│   └── wakeup_latency_stats.h
├── tcp/
│   ├── tcp_retransmit.bpf.c
│   ├── tcp_retransmit_bpf.cpp
│   ├── tcp_retransmit_bpf.h
│   ├── tcp_retransmit_stats.h
│   ├── tcp_counter_shared.h
│   └── tcp_rate.h
└── block/
    ├── block_io.bpf.c
    ├── block_io_bpf.cpp
    ├── block_io_bpf.h
    ├── block_io_stats.h
    └── request_layout.c
```

原 `scheduler/wakeup_latency_shared.h` 由Scheduler和Block共同使用，现归为 `common/latency_shared.h`；只改文件名和引用，结构体、字段、Map布局和统计算法保持不变。项目根目录的 `common/` 仍仅放构建配置，与 `ebpf/common/` 的运行时共用代码区分。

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

- CPU：从 `/proc/stat` 相邻差值计算使用率和 I/O wait 比例；计数回退/零增量不生成有效区间。
- Memory：从 `/proc/meminfo` 采集 MemTotal、MemAvailable 和 MemFree。
- Disk：从 `/proc/diskstats` 采集读写次数与字节数。
- Network：从 `/proc/net/dev` 采集收发字节数与包数。
- Process：通过 `./observer --pid PID` 采集进程 CPU 时间、RSS 和线程数。
- Scheduler eBPF：通过 `sched/sched_switch` 与 per-CPU map 统计上下文切换次数。
- Wakeup-to-run eBPF：按任务TID关联唤醒、运行及退出事件，内核侧双缓冲直方图，提供样本数、平均值、近似P50/P95/P99与观测max（us）。不是全部调度等待或应用端延迟。
- TCP eBPF：重传及发送/接收 RST 累计计数，按真实单调时钟间隔差分得到 events/s；首次采样没有速率，正常 FIN 不等于 RST。
- Block IO eBPF：raw tracepoint 按 request 指针关联首次 issue 到最终 complete，处理重复 issue、部分完成和重排队/合并；双缓冲直方图提供请求数、平均值、近似 P50/P95/P99 与周期 max（us）。不是应用端完整 I/O 延迟。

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
| `RK3568_LAYOUT_COMPILER` | 解析 request 布局的 ARM64 GCC；交叉编译默认使用 toolchain 的 C 编译器，本机构建须单独指定 |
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

Block 额外生成 `build/block_request_layout.h`，从匹配 BSP 的 prepared headers 计算 `request.__data_len` 偏移，不能复制另一内核的结果。更换 BSP 后必须核对 raw tracepoint 参数、请求生命周期和 `.config`，重新构建并验证。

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

窗口显示 CPU、Memory、CPU0..3切换次数、wakeup-to-run样本数及近似P50/P95（us）、TCP重传和Block IO指标，以及 NORMAL/WARNING/UNKNOWN 诊断结果。内存 usage 使用 `total - available`。Disk/Network/Process 同样支持解析并保存最近对象，当前展示版不增加独立面板。

固定诊断规则（没有 AI 或外部服务）：

| 条件 | 问题 | 原因 | 建议 |
| --- | --- | --- | --- |
| 对齐窗口CPU >90%且wakeup-to-run P95 >5000 us，样本≥20，连续3个窗口 | CPU竞争异常 | CPU高且唤醒后等待CPU持续增大，疑似竞争 | 检查可运行任务、亲和性与线程负载 |
| 同窗 Block P95 >10000 us、样本≥20、关联质量有效且 CPU iowait >5%，连续2个有效窗口 | 存储延迟异常 | 慢请求分布与系统等待同时升高，疑似瓶颈 | 结合设备负载/阻塞任务定位；不声称拆分排队与设备服务 |
| 同窗重传 >5 events/s 且发送+接收 RST >1 events/s，连续2个有效窗口 | 网络质量异常 | 系统级两类相关证据同时持续升高 | 检查拥塞、对端及连接中断；不能确定物理丢包或同一连接 |

CPU规则不再用切换次数升高推断竞争。为兼容原有首次采样行为仍预热至少3个Scheduler历史样本；CPU和延迟窗口的起止偏差均须≤50ms。重复窗口不推进连续计数，缺口和无效样本中断计数。阈值集中在 `dashboard/diagnosis_rules.py`，目前是待校准初始值，不是通用故障判定标准。

新 I/O/网络规则正常恢复需2个有效正常窗口，缺失/过期/低质量和重复窗口不推进恢复；仅慢IO、仅重传或仅RST提供弱线索（UNKNOWN），不直接作强告警。保留最多8个窗口、5秒时效内的CPU历史用于配对，端点容差50ms。接收时间仅判断新鲜度，不用PC时钟和板端时钟作差；重发同一窗口不刷新新鲜度。CPU规则沿用第二轮3窗触发、有效正常窗恢复。

可通过命令行调整规则；默认运行方式不变：

```bash
python3 dashboard/main.py --port 5000 --cpu-threshold 90 \
  --wakeup-p95-us 5000 --wakeup-min-samples 20 --cpu-sustain-windows 3 \
  --io-p95-us 10000 --io-min-samples 20 --io-iowait-percent 5 \
  --network-retransmit-rate 5 --network-reset-rate 1 --recovery-windows 2
```

新增 `scheduler_latency` 并扩展已有 `block_io_stats`、`tcp_retransmit_stats` payload，沿用TCP JSON newline及可选的板端单调时间窗口字段。Dashboard兼容旧Agent，但旧数据缺少分布/速率/窗口时相关规则返回UNKNOWN，不回退到旧标量阈值。Scheduler/TCP 的 `cpu=-1` 总计不能再与分CPU相加。RST send+receive 是事件数，loopback一次重置可出现两个事件，不是唯一连接数。

任一规则确认异常时为WARNING，并保留其他UNKNOWN规则的缺失原因；没有异常但有规则无法评估时为UNKNOWN；全部必要规则可评估且均未触发才为NORMAL。空延迟窗口的分位数为null，不显示0延迟；无IO完成时不能判断存储延迟正常。超过5秒的旧数据不参与判断。CPU曲线和新鲜度使用PC单调时钟；同窗关联使用板端单调区间，不依赖PC与板端墙钟同步。

实现、分桶边界、短时板端结果与限制见 [调度延迟验证报告](docs/scheduler_latency_validation.md)。

第三至第五轮早期验证见 [Block I/O](docs/block_io_distribution_validation.md)、[TCP](docs/tcp_network_validation.md) 和 [关联诊断/测试](docs/correlated_diagnosis_validation.md)。随后[最终收尾实测](docs/final_block_and_cpu_validation.md)已完成CPU竞争正向闭环：受控nice权重差负载下，CPU100%、wakeup-to-run P95=16384us，连续3个同窗触发WARNING；负载解除后CPU约0.255%、P95=56.584us，CPU规则恢复NORMAL，第二次短测再次复现。阈值未调整；I/O及网络强告警仍未实机正向验收。

最终审查还通过聚合调用栈确认Block flush序列的重复complete通知，修复数据阶段提前删除request时间戳的问题。修复后16153次issue/逻辑完成匹配，unmatched=0、flush数据阶段延迟消费522次；保留原始异常计数和换代丢弃诊断，不承诺所有负载绝对无损。历史测试数字及口径不覆盖、不回写。

GUI 不依赖 VSCode。无桌面 DISPLAY 的 SSH 终端不能直接显示窗口；应从 Ubuntu 桌面会话启动。开发测试可设置 `QT_QPA_PLATFORM=offscreen`，仅用于自动化测试而非桌面展示。

PC 端回归测试（真实 localhost TCP socket + Qt 无显示窗口，覆盖解析、规则、半包、重连和退出）：

```bash
QT_QPA_PLATFORM=offscreen python3 -m unittest discover -s dashboard/tests -v
```

## 性能与故障实验

以下Phase10为旧版本历史结果，不能替代当前未提交版本的性能数据：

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

第三至第五轮25秒空闲对照：Scheduler开启、Block/TCP关闭时Agent约0.197%单核CPU、1700KiB RSS；全部开启约0.276%、3288KiB，Threads均为1。非随机短测，只代表该次Agent用户态观测，未测BPF内核总开销，不能直接解释为新旧实现增量成本。详见关联诊断报告。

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
