# AI 业务测试：四路 Mosaic

公开版使用示例部署路径，实测数值未改动；原始日志、采样数据及截图已移出仓库本地归档。

## 多路支持情况

当前项目和已部署可执行文件支持四路。采用现有四路 `config/config_mosaic.yaml`，未修改源码、配置文件、模型、队列容量或输入输出地址：

```bash
cd /path/to/apps/ai_stream_demo
./run.sh ./config/config_mosaic.yaml
```

`config_multi.yaml` 只有两路，因此本次选择既有四路 Mosaic 配置，而非改写它。四路各自执行 MPP/RGA/RKNN/Overlay，最后合成为一路 **1024×768@10 FPS** 输出至 `live/mosaic`。这不是四路独立编码推流场景，不能与其性能数据直接等同。

Ubuntu 同时向 `live/input0`–`live/input3` 发布已有测试视频，每路 **768×576@10 FPS**。四路 `camera0`–`camera3` 均确认第一次推理后开始计时。

## 60 秒结果

窗口：2026-10-14 **20:28:47.286–20:29:47.600 UTC+8**，持续 **60.31 秒**。收到 900 条 Metric，各基本指标与总计统计均有 60 个样本。

| 指标 | 四路结果 | 空闲对比 |
| --- | ---: | --- |
| 整机 CPU 平均 | 31.3015% | 增加 31.1555 个百分点 |
| 整机 CPU 最小 / 最大 | 28.4264% / 36.5239% | 没有 CPU 满载 |
| 平均内存使用 | 315.69 MiB / 8.088% | 增加 107.73 MiB |
| 平均 available | 3,673,810.87 KiB | 比单路进一步下降 |
| 全 CPU context switch 平均 | 2,655.03 次/周期 | 约为空闲 13.12 倍 |
| context switch 最大 / 合计 | 2,913 / 159,302 次 | 60 个周期 |
| 全 CPU TCP 重传合计 | 0 | 未触发网络质量规则 |
| Block IO 完成数 | 9 | 3/60 个周期非零 |
| Block IO 加权平均 / 最大延迟 | 244.33 / 406 us | 未触发存储延迟规则 |

## Network / Disk

- `eth0` RX **1.96128 Mbit/s**，TX **1.01587 Mbit/s**；累计计数区间 **58.999 秒**。
- RX 增量 **14,464,120 bytes**，TX 增量 **7,491,874 bytes**。
- RX 约为单路的 **3.94 倍**，对应四个 RTSP 输入。输出是一个 Mosaic RTMP 流，因此 TX 不要求达到单路的四倍。
- `mmcblk0` 读增量 **0 bytes / 0 operations**，写增量 **69,632 bytes / 9 operations**；没有板端视频文件持续读取。
- Disk/Network 来自 Dashboard 已收到的原始 Metric；目前 GUI 没有它们的独立曲线面板。

## AI 运行证明与诊断

- AI PID **1621**，Threads **23**，结束 VmRSS **74,160 KiB**。
- NPU 中途/结束抽查 **82% / 84%**，证明实际异构计算负载提高。
- Observer 仍为 **VmRSS 1,720 KiB、Threads 1**。
- 四路业务日志均持续输出 `inference=` 与检测框结果；Mosaic 日志包含 `active_streams=4`、`output_fps` 接近 **10 FPS**。
- 55 次诊断快照均为 NORMAL，未命中当前规则。虽然 context switch 明显高于空闲，CPU 最大值仍小于 90%，所以不能触发“CPU竞争异常”。
- NPU 负载不在当前 Observer Metric 和固定规则中；上述 NPU 数值是额外读取板端 debugfs 得到的抽查值，不是 Dashboard 自动诊断结果。

四路业务在 60 秒结束后继续保持运行，用于 Dashboard 断连恢复测试；最后通过已验证 PID 的 SIGINT 主动停止。

## 记录说明

四路推理日志、Dashboard 原始指标、截图和板端检查记录保存在本地归档中；公开报告保留数值与业务运行证据的文字说明。

参见 [测试总报告](AI_Workload_Test_Report.md) 与 [断连恢复实验](test_dashboard_recovery.md)。
