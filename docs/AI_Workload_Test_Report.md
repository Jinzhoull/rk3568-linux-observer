# RK3568 AI视频业务压力测试

本文件是公开发布版：地址、账号及部署路径已替换为示例占位符，实测数值和限制未改动。原始采样、进程检查、日志、截图与校验清单已移出仓库本地归档，不随公开项目发布。

## 环境

测试日期：**2026-10-14**。测试与监控启动于 Ubuntu PC 时间 **20:25:46 UTC+8**，结束于 **20:30:16**。所有业务负载运行在真实 RK3568，未使用伪造指标或 PC 模拟 AI 替代板端执行。

| 项目 | 实际环境 |
| --- | --- |
| RK3568 | Topeet，4 × Cortex-A55，aarch64 |
| Kernel | **Linux 5.10.160** |
| 内存 / Swap | 3,997,076 KiB / 0 |
| RK3568 / Ubuntu 地址 | 分别使用板卡与 Dashboard 主机地址；公开示例为 `192.168.x.x` |
| Observer | 已部署可执行文件；Scheduler、TCP retransmit、Block IO **eBPF enabled** |
| Dashboard | PyQt5 5.15.11 / pyqtgraph 0.13.3；真实 Ubuntu X11 桌面窗口；TCP Server `0.0.0.0:5000` |
| AI | 现有 YOLO pipeline，YOLOv5n 320×320 INT8 |
| 视频输入 | Ubuntu MediaMTX v1.20.1 + FFmpeg 循环发布现有 `test.mp4`；H.264，768×576，10 FPS |
| 单路 | 既有 `config/config.yaml`；RTSP 输入，RTMP 输出 `live/demo` |
| 四路 | 既有 `config/config_mosaic.yaml`；四路 AI 合成 1024×768@10 FPS 的一路 `live/mosaic` |

本次使用板端已有二进制，没有重新编译或替换程序。AI 二进制 SHA-256 与本机现有 `build-release/ai_stream_demo` 一致：

```text
AI:       a786126b2dac8e4433183ede8857cc9a48a51e83bd62d64ee0093c8ca99cd973
Observer: d0919eeb4684ac4864ac7b3c109462157864482b1c430bfa34dee70025e9913d
```

更完整的内核、程序/BPF object 与配置指纹保存在本地归档的环境记录中。

## 启动与测试方法

Ubuntu 监控系统的正常启动方式：

```bash
cd /path/to/workspace/linux_observer
source .venv/bin/activate
python3 dashboard/main.py
```

本次自动化记录由项目之外的临时测试脚本调用**原有 `dashboard.main.main()` 入口**，订阅窗口现有的 Metric/连接信号，并截图保存原窗口。没有覆盖任何 Collector、eBPF、EventLoop、Queue、传输协议或诊断规则。窗口在 Ubuntu 桌面实际显示，不是 offscreen 测试。

RK3568 Observer 启动命令：

```bash
ssh user@192.168.x.x
cd /path/to/apps/linux_observer
./observer
```

三个挂载确认日志均出现：

```text
Scheduler eBPF attached to tracepoint/sched/sched_switch
TCP retransmit eBPF attached to tracepoint/tcp/tcp_retransmit_skb
Block IO eBPF attached to block_rq_issue/block_rq_complete
```

Ubuntu 使用项目文档里的既有 MediaMTX 与 FFmpeg 测试源：

```bash
cd /path/to/workspace/mediamtx
./mediamtx mediamtx.yml
```

单路输入发布器在另一个终端启动：

```bash
cd /path/to/workspace/mediamtx
ffmpeg -nostdin -hide_banner -loglevel warning \
  -re -stream_loop -1 -i test.mp4 -an -c:v copy \
  -f rtsp -rtsp_transport tcp rtsp://127.0.0.1:8554/live/input
```

单路业务在板端部署目录（示例 `/path/to/apps/ai_stream_demo`）执行 `./run.sh`，没有修改参数。四路则启动同样参数的四个发布器，路径分别为 `live/input0`、`live/input1`、`live/input2`、`live/input3`，并在板端执行 `./run.sh ./config/config_mosaic.yaml`。未使用只有两路的 `config_multi.yaml`，也未改写任何配置。

上述账号、IP 和路径都是占位示例，执行前替换为自己的环境；板卡账号须具备 BPF 加载权限。本次真实测试使用的是原有效配置。

测量顺序：空闲 60 秒 → 单路初始化与首次推理/发布确认 → 单路 60 秒 → 停止单路 → 四路初始化与全部首次推理确认 → 四路 60 秒 → 保持四路业务，停止 Dashboard 10 秒 → 重启 Dashboard，观察恢复 15 秒。启动预热不混入各 60 秒稳态统计。

## 统计口径

- 三个主场景实际测量 **60.25 / 60.27 / 60.31 秒**；额外的几百毫秒来自中途只读检查。每场景恰好收到 **60 个 CPU/Memory/Disk/Network/Block IO 样本、900 条 Metric**。
- CPU 为 `/proc/stat` 的四核整机使用率，100% 表示整机满载；不能直接与只以一个 CPU 为 100% 的进程 CPU 百分比比较。
- Memory 为 `MemTotal - MemAvailable` 的系统使用量，不等于 AI 进程 RSS。MiB = KiB / 1024。
- Scheduler/TCP 只使用 `cpu=-1` 总计。每场景各收到 300 条此类消息，其中总计 60 条；不再与 CPU0..CPU3 重复累加。
- Block IO 次数为周期完成数之和，平均延迟按 `sum(io_count × avg_latency_us) / sum(io_count)` 加权，最大延迟取周期最大值的最大值。无 IO 的周期不稀释平均延迟。
- Network 为首末累计 byte 差值除以本机到达时间差，约 **59 秒**；列出实际 `eth0` 业务接口，未混合 wlan0 背景流量。速率包含业务、Observer 上传和 SSH 流量，不是纯编码码率。
- Disk 只列整盘 `mmcblk0`，不与分区重复累加；首末累计计数之差约覆盖 59 秒。
- 诊断快照另以 GUI 定时器记录，其数量与每秒 Metric 样本数量不同。
- 板端时钟比 PC 快约 **575.03–575.04 秒**。测量窗口、速率与截图时间均用 PC 时钟/单调时钟，**没有使用板端 Unix timestamp 做跨端时间差**。

## 测试结果

表中 CPU、Memory、Scheduler 为窗口平均；TCP 为重传合计；Block IO 为 `完成次数 / 加权平均延迟 / 最大延迟`。

| 场景 | CPU | Memory 使用 | Scheduler 全CPU次数/周期 | TCP 重传 | Block IO（次数 / avg us / max us） |
| --- | ---: | ---: | ---: | ---: | --- |
| Idle | 0.1460% | 207.95 MiB | 202.43 | 0 | 27 / 257.56 / 1,036 |
| AI单路 | 6.8471% | 235.04 MiB | 788.20 | 0 | 17 / 303.82 / 1,584 |
| AI四路 Mosaic | 31.3015% | 315.69 MiB | 2,655.03 | 0 | 9 / 244.33 / 406 |

| 场景 | eth0 RX Mbit/s | eth0 TX Mbit/s | CPU 最大 | NPU 抽查（中途/结束） | AI结束 RSS / Threads |
| --- | ---: | ---: | ---: | --- | --- |
| Idle | 0.00145 | 0.03323 | 5.0000% | 0% / 0% | 无 AI |
| AI单路 | 0.49744 | 0.58682 | 10.6061% | 24% / 36% | 29,036 KiB / 7 |
| AI四路 Mosaic | 1.96128 | 1.01587 | 36.5239% | 82% / 84% | 74,160 KiB / 23 |

单路比空闲 CPU 增加 **6.7011 个百分点**、系统内存增加 **27.08 MiB**、context switch 增至 **3.89 倍**。四路比空闲 CPU 增加 **31.1555 个百分点**、系统内存增加 **107.73 MiB**、context switch 增至 **13.12 倍**；RX 约为单路 **3.94 倍**，与四路 RTSP 输入相符。

四路业务日志持续出现四个 camera 的推理结果，以及 `Mosaic output=... output_fps≈10 active_streams=4`，确认不是只加载模型后空转。NPU 抽查由板端 debugfs 提供，当前 Observer 没有 NPU Metric，不能把此数据写成 Dashboard 已实现的 NPU 功能。

Observer 从空闲到四路、断连及恢复后的检查均保持 **VmRSS 1,720 KiB、Threads 1**。本测试时间有限，不据此声称已通过长时间内存泄漏验收。

## 规则诊断

本次三个主场景都没有触发 WARNING：CPU 最大值低于 90%，各周期平均 IO 延迟低于 10,000 us，TCP 重传没有超过 5 次。四路 context switch 上升明显，但“CPU竞争异常”是 CPU >90% 与切换升高的组合条件，不会仅因多线程增多就报警。

Dashboard 的 NORMAL 表示固定规则没有命中，**不是 NPU、端到端延迟、AI 精度、帧丢弃或所有系统故障都正常的证明**。本次真实业务没有触发三个异常阈值，不能把先前的模拟规则测试当作本次真实业务告警实测。

## TCP 断连恢复

- 退出 Dashboard 进程 **11591**，保持四路 AI **1621** 与 Observer **1524** 运行；5000 端口确实停止监听。
- 关闭接收端 10 秒期间，Observer 记录 **10 次上传批次失败**，原 PID 不变，进程 CPU tick 继续增加，EventLoop 未因连接失败退出。
- 新 Dashboard 进程 **12341** 重新监听后约 **0.44 秒**自动恢复接收。
- 随后 15.31 秒收到 **225 条 Metric**，七类指标全部恢复；恢复后 CPU 平均 **31.8306%**，符合四路负载仍在运行。
- 最终 Observer 退出统计：`tcp_connect_failed_count=9`、`tcp_send_failed_count=1`；三个 eBPF 模块 `dropped_metrics=0`、`map_read_errors=0`；无效 JSON 行 **0**。
- 关闭 Server 引起上传失败，不等于制造 TCP 重传。此故障实验没有注入丢包，未实测触发“网络质量异常”规则。

详细时间线见 [test_dashboard_recovery.md](test_dashboard_recovery.md)。

## Block IO 业务观察

三场景都捕获到非零 `block_io_stats`，但多数周期为零：Idle 6/60、单路 4/60、四路 3/60 个周期有完成 IO。

`mmcblk0` 在三个稳态窗口的读字节增量均为 **0**，写字节分别增加 **217,088 / 106,496 / 69,632 bytes**。当前默认输入是 RTSP，MP4 文件由 Ubuntu 读取；RK3568 的视频输入走网络和 MPP/RGA buffer，没有持续普通文件读盘。零值周期符合输入方式，不足以判定 Block IO 失效；非零 IO 中还有系统背景写入，不能简单归因于视频。

本次没有加入 dd/fio 或改为板端文件输入，也没有把摄像头 DMA 说成本次实际输入。本次使用的是 RTSP 测试源，而非真实摄像头。

## 发现的问题与限制

1. **两端时钟不同步**：板端比 PC 快约 9 分 35 秒。现有 Dashboard 使用本地单调时钟，展示和本次统计有效，但不能直接按两端 wall clock 对齐其他日志。
2. **Block IO 部分 complete 未匹配**：最终诊断 `block_unmatched_complete_count=18`、`complete_lookup_fail_count=18`，同时成功关联 143 次、issue 保存成功 152 次，map 更新失败/满计数均为 0。没有修改关联逻辑；本次证明能得到有效 IO 统计，但不能声称 complete 覆盖率为 100% 或已确定未匹配根因。
3. **网络和磁盘 UI 覆盖有限**：目前 Dashboard 解析并保留这两类数据，但没有独立曲线面板；本报告用已收到的 Metric 做差分统计。
4. **Publisher 内部失败计数非实时暴露**：最终通过退出日志核验，故障期间只观察批次失败和进程状态。
5. **断连期间数据不补发**：此次验证恢复后的新指标，不是持久化可靠交付。
6. **未达到真实告警阈值**：本测试不支持宣称三个 WARNING 已在真实业务中触发；NPU 接近高负载也不在现有规则范围内。
7. **短窗口与输入范围**：每场景只测约 60 秒，未执行长时间稳定性、摄像头输入、端到端延迟或准确率测试。四路用 Mosaic 配置，不是四路独立编码输出。

单路与四路 RTMP 日志各出现一次 `HandShake: client signature does not match!`，但随后发布成功并持续工作，未导致本次场景失败；本次未更改组件或继续扩大到握手实现排查。

## 结论

**Linux Observer 能够监测真实 RK3568 AI 视频业务运行状态**：空闲、单路、四路业务的 CPU、内存、调度切换和网络流量有清晰变化，eBPF 指标经现有 TCP 链路持续送达原 Dashboard；GUI 展示与规则状态正常更新。

接收端退出没有中止业务或 Observer，Dashboard 重新启动后自动恢复上传。固定规则在本次负载未超过阈值时没有报警；对异常规则触发的真实业务验证，以及上面列出的统计/功能边界，仍需专项实验。

## 公开报告

- [空闲基线](test_ai_baseline.md)
- [默认单路](test_ai_single_stream.md)
- [四路 Mosaic](test_ai_multi_stream.md)
- [Dashboard 断连恢复](test_dashboard_recovery.md)

原始 JSON/JSONL、重复校验清单、程序日志、进程检查及四张实际截图均已移出公开仓库，保存在本地归档中。附件含本机目录、连接信息，截图也包含实际 IP；本次整理没有改写截图或删除原始业务证据。公开报告不保留指向已移出附件的失效链接。

本次测试前后两个项目已有文件的 SHA-256 清单逐字一致，包括 Observer 未提交的 Dashboard 代码与 AI 已存在的 `src/main.cpp` 改动。源码、配置、二进制未更改。测试结束已关闭本次启动的所有业务、Observer、Dashboard、发布器与 MediaMTX；未删除视频或模型。
