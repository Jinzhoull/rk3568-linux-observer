# AI 业务测试：空闲基线

公开版本保留实测结果；原始日志、采样数据及含连接信息的截图已移出仓库本地归档。

## Idle

- 测试日期：2026-10-14，时间以 Ubuntu PC 的 UTC+8 时钟记录。
- 测量窗口：20:25:50.144–20:26:50.398，持续 **60.25 秒**。
- AI 视频未启动；Observer 与三个 eBPF 模块开启。Ubuntu MediaMTX 仅监听，尚未发布输入视频。
- 收到 900 条 Metric，CPU/Memory/Disk/Network/Block IO 各 60 个样本。Scheduler、TCP 各包含每 CPU 和 `cpu=-1` 总计，统计时只用总计。

CPU average: **0.1460%**；最小 0%，最大 5%。这是四核整机 CPU 利用率，不是单个进程的 top CPU。

Memory: total **3,997,076 KiB**；平均 available **3,784,130.93 KiB**；按 `total - available` 计算平均使用 **207.95 MiB / 5.328%**。

Scheduler context switch: 全 CPU 平均 **202.43 次/周期**，最大 **335 次**，60 周期合计 **12,146 次**；名义采集周期为 1 秒。

TCP retrans: 全 CPU 重传合计 **0**，单周期最大 **0**。

Block IO: 完成 IO 合计 **27**，6/60 个周期非零；按 IO 次数加权的平均延迟 **257.56 us**，周期最大延迟的最大值 **1,036 us**。

## 网络和磁盘

- `eth0` RX **0.00145 Mbit/s**，TX **0.03323 Mbit/s**，包含 Observer 上传及测试 SSH 流量。
- 网络速率由首末累计计数差计算，实际计数区间 **58.996 秒**，不把累计计数直接当作速率。
- 整盘 `mmcblk0`：读操作增量 0、读字节增量 0；写操作增量 27、写字节增量 **217,088 bytes**。
- `mmcblk0p6` 是同一设备分区，不与整盘重复累加。没有 AI 时仍存在背景写入，不能把后续所有 Block IO 都归因于 AI。

## 诊断和资源

- 固定规则未触发 WARNING，记录到的 55 次诊断快照均为 NORMAL。
- Observer 中途和结束检查均为 **VmRSS 1,720 KiB、Threads 1**。
- NPU 抽查 **0%**，确认没有 AI 推理负载。

## 记录说明

结果来自测试期间 Dashboard 实际收到的 Metric 与板端只读检查，原始记录保存在本地归档中。公开仓库不包含临时附件，也不提供已移出仓库的失效链接。

统计方法、环境与限制见 [总报告](AI_Workload_Test_Report.md)。
