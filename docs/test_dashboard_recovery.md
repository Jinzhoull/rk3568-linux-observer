# AI 运行期间的 Dashboard 断连恢复

公开版保留实测时间线、计数及日志摘录；含原始连接信息的完整日志、采样数据和截图已移出仓库本地归档。

## 测试条件

四路 AI PID **1621** 与 Observer PID **1524** 从故障前到恢复后保持不变。仅停止并重新启动 PC Dashboard 进程，未停止 MediaMTX、输入发布器或网络接口。

第一次 Dashboard PID **11591**；重启后的新 PID **12341**，是真实进程退出和重新启动，不只是清空显示。

## 时间线

所有时间为 2026-10-14，Ubuntu PC UTC+8。

| 时间 | 动作 / 观测 |
| --- | --- |
| 20:29:48.403 | 对原 Dashboard 发退出信号；四路 AI 保持运行 |
| 20:29:48.642 | TCP Server 停止；检查 5000 端口已无监听 |
| 20:29:48.649 | 原 Dashboard 进程正常退出 |
| 随后 10 秒 | 保持接收端关闭，未重启 Observer 或 AI |
| 20:29:59.046 | 检查到 Observer/AI 仍是原 PID，NPU 负载 78% |
| 20:29:59.600 | 新 Dashboard 已监听 `0.0.0.0:5000` |
| 20:30:00.041 | Observer 自动重新连接 |
| 20:30:00.044 | 新 Dashboard 收到第一条 Metric，监听后约 **0.44 秒**恢复 |
| 20:30:14.911 | 完成约 15 秒恢复观察 |

## 验证结果

- Observer 没有退出，AI 没有停止；测试没有人工重新连接 Observer。
- 断连窗口记录到 **10 次** `Unable to publish metric batch`，说明 timerfd 驱动的采集/聚合流程仍在尝试上传。
- Observer `/proc/1524/stat` 的用户 CPU tick 从故障前 **23** 增至故障中 **26**，进程仍在推进；其 Threads 保持 **1**。
- 恢复观察持续 **15.31 秒**，收到 **225 条 Metric**：CPU/Memory/Disk/Network/Block IO 各 15 条，Scheduler/TCP 各 75 条（含分 CPU 和总计）。
- CPU 平均 **31.8306%**，内存平均使用 **320.49 MiB**，全 CPU context switch 平均 **2,650.40 次/周期**，符合仍在运行的四路负载。
- JSON 无效行累计 **0**；没有出现 eBPF map 读取错误或 eBPF Metric 队列丢弃。

最终正常关闭 Observer 后，原生日志输出：

```text
Scheduler eBPF stats: dropped_metrics=0, map_read_errors=0
TCP retransmit eBPF stats: dropped_metrics=0, map_read_errors=0
Block IO eBPF stats: dropped_metrics=0, map_read_errors=0
TCP publisher stats: connect_failed=9, send_failed=1
```

TCP 计数在本次新启动的 Observer 中初始化为 0；最终连接失败累计 **9**、发送失败累计 **1**。目前没有实时输出这些计数的接口，因此不能声称在故障期间直接读取了实时内部计数：本测试用失败日志确认持续运行，再用退出统计验证累计值。

## 边界

- 停止 TCP Server 引起连接拒绝/发送失败，不等于主动制造 TCP 重传；本次未修改网络或注入丢包。
- `tcp_retransmit_stats` 恢复窗口仍为 **0**，因此没有“网络质量异常”告警。这不妨碍证明 TCP Publisher 的断连恢复有效。
- 未发送成功的旧周期 Metric 不会补发。本次验证的是恢复后持续收到新指标，不是可靠离线存储。
- 实验结束后主动停止本次启动的所有程序，5000/8554/1935 端口恢复为空闲。

## 记录说明

原始 Observer 日志、故障前/中/后进程检查、恢复采样与截图保存在本地归档中。公开版保留上述日志摘录与完整实验结论。

参见 [测试总报告](AI_Workload_Test_Report.md)。
