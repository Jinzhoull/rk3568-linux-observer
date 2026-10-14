# AI 业务测试：默认单路视频

公开版的路径和地址已替换为占位示例，实测数值未改动。原始日志、采样数据及截图已移出仓库本地归档。

## 启动方式

在 RK3568 已有部署目录执行，未覆盖任何默认参数：

```bash
cd /path/to/apps/ai_stream_demo
./run.sh
```

使用原 `config/config.yaml`：YOLOv5n 320×320 INT8、`max_frames: 0`、`queue_capacity: 3`，输入 `rtsp://192.168.x.x:8554/live/input`，输出 `rtmp://192.168.x.x:1935/live/demo`。这里的地址是示例占位符，实际测试使用了配置中的有效主机地址。

Ubuntu 用已有 `mediamtx/test.mp4` 循环发布 H.264 RTSP。视频为 **768×576、10 FPS**；RK3568 实际执行 FFmpeg → MPP Decode → RGA → RKNN → Overlay → MPP Encode → RTMP。

模型加载、第一次推理及 RTMP 发布成功后才开始计时，启动预热不混入稳态统计。

## 60 秒结果

窗口：2026-10-14 **20:27:18.116–20:28:18.386 UTC+8**，持续 **60.27 秒**。收到 900 条 Metric，各基本指标与总计统计均有 60 个样本。

| 指标 | 单路结果 | 空闲对比 |
| --- | ---: | --- |
| 整机 CPU 平均 | 6.8471% | 增加 6.7011 个百分点 |
| 整机 CPU 最大 | 10.6061% | 未达到 CPU >90% 规则阈值 |
| 平均内存使用 | 235.04 MiB / 6.021% | 增加 27.08 MiB |
| 平均 available | 3,756,400.07 KiB | 比空闲减少 |
| 全 CPU context switch 平均 | 788.20 次/周期 | 约为空闲 3.89 倍 |
| context switch 最大 / 合计 | 927 / 47,292 次 | 60 个周期 |
| 全 CPU TCP 重传合计 | 0 | 没有重传告警 |
| Block IO 完成数 | 17 | 4/60 个周期非零 |
| Block IO 加权平均延迟 | 303.82 us | 按 IO 次数加权 |
| Block IO 最大延迟 | 1,584 us | 未达到存储延迟告警阈值 |

## Network / Disk

- `eth0` RX **0.49744 Mbit/s**，TX **0.58682 Mbit/s**；首末累计计数区间 **58.997 秒**。
- 相应 RX 增量 **3,668,476 bytes**、TX 增量 **4,327,590 bytes**，可观察到 RTSP 输入和 RTMP 输出的业务流量。
- 流量也包含 Observer 上传及 SSH，不是隔离后的纯视频码率。
- 整盘 `mmcblk0` 读增量 **0 bytes / 0 operations**，写增量 **106,496 bytes / 17 operations**。
- 视频文件在 Ubuntu 上由 FFmpeg 读取；RK3568 输入是 RTSP，不存在板端持续读取该 MP4 的过程。板端主要是网络、MPP/RGA DMA buffer；少量 Block IO 不能单凭本统计归因于视频。
- 多数周期 `block_io_stats=0`，但捕获到了非零统计；本次没有添加 dd/fio 压力替代真实业务。

## 真实 AI 与诊断证据

AI 进程 PID **1566**。中途/结束 NPU 负载抽查 **24% / 36%**；结束 VmRSS **29,036 KiB**，Threads **7**。Observer 同期仍为 **1,720 KiB、1 个线程**。

业务日志确认：

```text
RKNN model loaded: input=320x320x3, outputs=4
RGA decoded-buffer path: direct DMA32, source memcpy eliminated
MPP encoder initialized: H.264 768x576 @ 10 fps, bitrate=552960
RTMP/FLV sink opened: rtmp://192.168.x.x:1935/live/demo
[camera0] video_output=600 latest_detection_pts=826
[camera0] inference=360 source_pts=828 detections=7
```

这里的帧计数来自整个进程日志，包括预热，不作为精确 60 秒窗口 FPS 测量。日志中的检测结果证明业务实际进行了 RKNN 推理。

54 次诊断快照均为 NORMAL；没有达到 CPU竞争、存储延迟或 TCP重传规则阈值。NORMAL 表示当前固定规则未命中，不代表覆盖所有业务性能问题。

测量后由测试控制器对已验证的 AI PID 发送 SIGINT 结束业务。SSH 返回 255 是此次主动信号终止的结果，不计作测量期间的业务崩溃。

## 记录说明

统计来自 Dashboard 实际接收的 Metric；业务确认来自 AI 日志与板端进程/NPU 检查。含本机连接信息的完整附件已本地归档，公开版保留上述数值、脱敏日志摘录与限制。

参见 [测试总报告](AI_Workload_Test_Report.md)。
