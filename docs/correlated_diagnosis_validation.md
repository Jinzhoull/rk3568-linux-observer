# 多指标同窗诊断与联合验证（第五轮）

> 本文为第五轮历史记录。后续最终收尾已完成CPU竞争正向WARNING及恢复、第二次复现和Block flush生命周期修复；以[最终收尾报告](final_block_and_cpu_validation.md)为最新验收状态，本文数据保持原样。

## 架构与版本保护

基于main / a401323的前两轮未提交工作区连续扩展，未git add/commit/push，未覆盖旧部署或旧报告。仍为单线程Agent：eBPF Map→timerfd→MetricQueue→Aggregator→TCP JSON newline→既有Dashboard/DiagnosisEngine。没有新数据库、事件存储平台或采集线程。

本轮主要文件：Block raw程序/loader与共享分布/冻结读取器；TCP三计数与时间差分；CPU iowait区间；Publisher扩展现有payload；Dashboard parser/engine/window_rules/widget/CLI；原生与Python测试、实机负载/采样/重放工具。Scheduler统计逻辑保留，仅把共用分位数算法抽到 `ebpf/common/latency_distribution.h`。

## 时间与状态定义

- 源端CPU/Scheduler延迟/Block/TCP均携带同板CLOCK_MONOTONIC窗口；墙钟timestamp仍为Unix毫秒，仅展示，不用于跨主机时差运算。
- CPU历史滑动保留最多8个区间，且只用本地接收后5秒内数据；与对应延迟区间起点、终点偏差均<=50ms才关联。历史是为了TCP分包/到达先后配对，不把多个不相干周期相加成一窗。
- PC到达时钟只判断新鲜度；不能当成源事件发生时刻。重发同窗不刷新时效，不推进持续/恢复；过期、样本不足、数据不可用、坏值均不能解释为正常。
- 总体WARNING优先于其他规则UNKNOWN；没有确认WARNING但任何必要规则不可评估→UNKNOWN；所有规则有效且均不触发→NORMAL。空IO窗本来就不能评估I/O延迟，不能为了总状态变绿制造0延迟。
- 每条规则包含observed、thresholds、data_quality、source windows、reason、evidence和recovery。WARNING证据可解释，但不是故障根因证明。

## 可配置初始规则

| 规则 | 有效证据/异常联合条件 | 持续与恢复 |
| --- | --- | --- |
| CPU竞争 | CPU>90%，wakeup-to-run P95>5000us，每窗>=20样本；CPU/延迟端点对齐 | 沿用第二轮连续3个唯一有效窗口触发；有效正常窗恢复；保留3个Scheduler历史样本预热 |
| I/O瓶颈线索 | request-first-issue-to-final-complete P95>10000us，每窗>=20匹配样本，quality_ok=true，同窗CPU iowait>5% | 连续2个有效唯一窗口触发；2个有效正常窗恢复；单项慢IO为弱线索UNKNOWN |
| 网络异常线索 | 同窗重传>5 events/s 且收发RST之和>1 events/s；Reset可用、实际区间0.5..5秒 | 连续2个有效唯一窗口触发；2个有效正常窗恢复；只有重传或RST为UNKNOWN |

阈值集中于 `dashboard/diagnosis_rules.py`，通过main.py参数配置；**均为初始值，不是充分校准的生产阈值**。新规则使用轻量WindowGate，缺口中断连续性、乱序不推进计数、同窗冲突或失效不能恢复缓存正常状态。UNKNOWN不推进恢复计数，但保留曾经WARNING的内部标志以解释后续有效恢复。不是完整告警生命周期/通知系统。

CPU iowait来自同一个/proc/stat差分分母；它不是某个设备、进程或任务的确定阻塞时间，可能回退。任何字段回退/总差值0均使CPU区间无效并重建基线，避免无符号下溢污染规则。初次读数只有基线。

## 自动化验证

最终运行 `QT_QPA_PLATFORM=offscreen .venv/bin/python -m unittest discover -s dashboard/tests -q`：**78项通过**，包含原48项和本轮30项。旧测试仅调整新增规则所需的真实字段/窗口夹具，不删除已有有效性、三态、Scheduler、TCP半包/重连、GUI/退出断言。

本轮覆盖：已知多桶P50/P95；空IO=null；错误桶/单位/兼容字段拒绝；TCP实际0.5/1/3秒速率、first/reset无效、Reset缺失；IO两证据/小样本/坏质量/窗口错配/历史对齐；网络双信号/弱信号/正常FIN；唯一窗持续、重复/乱序/断窗、失效缓存、恢复中断、重放不刷新5秒时效；规则状态组合、UI数值/单位/空值。

5个原生可执行测试均通过：Scheduler BPF关联、Scheduler统计、Block BPF关联、CPU/TCP/共享分布统计、冻结槽读取重试/分窗。主机helper替身是逻辑测试；真正内核加载由下述板端完成。命令见 [tests/README.md](../tests/README.md)。

## 板端条件与可复现证据

2026-10-20；RK3568 ARM64、Linux5.10.160、4CPU、Buildroot2021.11，libbpf0.5.0，BTF/JIT/kprobes关闭。板端prepared配置除GCC可执行别名外相同。ARM64observer及三个eBPF ELF全部重新构建、真实加载附加；raw request字段偏移40。没有替换原有部署，使用新独立目录。测试结束无observer/stress-ng/validation_load残留，IO文件自行删除。**未进行长期稳定性或生产网络故障注入。**

本地证据目录：

- `build/round345_control/`：25秒Scheduler开启、Block/TCP关闭对照，原始JSONL、summary、退出日志、fdinfo及二进制SHA256。
- `build/round345_enabled/`：25秒idle、25秒8-worker stress-ng CPU、10秒恢复、25秒Direct/Dsync IO、10秒恢复、5秒FIN、5秒RST、5秒网络恢复；environment、metrics、各阶段决策、load日志和summary。
- `build/round345_final_replay_v3/`：最终parser/engine对以上真实原始记录重新评估，与采样时状态计数一致；含 `dashboard_io_replay.png`，**截图为真实数据录制回放，不是实时桌面或正向告警截图**。此前v2记录保留，不覆盖。
- 原始日志含本机连接信息，留在忽略的build，不直接随公开文档提交。

本轮Agent SHA256 `a0ea5e3b67cab7db4e93226f88942777cadb6798639a1b6932a31f964bcac8c8`；Block `5532c923bf1273f16279f645ea88e4e266d84e5f5afa0824287ba6d1da9e8835`；三个object及负载工具完整hash在environment。最终重建后的hash与实测相同；Dashboard最终代码在真实日志上另行重放。

## 实机结果与诊断效果

| 场景 | CPU平均 | Scheduler样本/P95 us（合并分布） | Block样本/P95 us（合并分布） | 重传 events/s | RST事件 |
| --- | ---: | --- | --- | ---: | ---: |
| Idle | 0.289% | 2605 / 64 | 15 / 11272.917 | 0 | 0 |
| CPU压力 | 96.421% | 2644 / 64 | 20 / 1024 | 0 | 0 |
| CPU恢复 | 0.747% | 1181 / 64 | 0 / null | 0 | 0 |
| IO压力 | 2.356% | 34346 / 64 | 15629 / 4096 | 0 | 0 |
| IO恢复 | 0.822% | 1118 / 64 | 3 / 1423.042 | 0 | 0 |
| 正常FIN | 1.659% | 1043 / 64 | 1 / 167.708 | 0 | 0 |
| 强制RST | 1.542% | 1059 / 64 | 3 / 1295.584 | 0 | 200（100发+100收） |
| 网络恢复 | 1.500% | 594 / 64 | 0 / null | 0 | 0 |

各阶段按接收时刻标记，边界窗可能跨负载切换。表中P95由阶段窗口桶相加重新计算，仅作描述；诊断始终用每个源窗口，不用阶段汇总值。

- CPU压力有1个窗口CPU=100%、P95=16384us，只连续1次，UNKNOWN观察；其他25窗CPU规则NORMAL，没有强行调阈值触发。汇总P95=64us不代表没有任何慢样本（max=21432.252us）。结束后CPU恢复，11窗CPU规则NORMAL。
- IO阶段26个窗口有18窗可正常判断、8窗因新unmatched保守UNKNOWN，无WARNING。一个实际正常窗：585请求、P95=4096us、iowait=22.556%；Block区间 `[13839071294730,13840071346331]`，CPU `[13839069986022,13840070049581]`，端点差约1.3ms，符合50ms容差。即使等待升高，P95未过阈值就不声称瓶颈。IO停止后样本不足，规则UNKNOWN而非“存储恢复正常”。
- 100次FIN无RST；100次abortive-close产生200方向事件，RST速率峰值40.002/s但重传0，所以6窗网络UNKNOWN弱线索；停止后5窗NORMAL。不是强WARNING恢复验收。
- 全程Map读错/上传失败/队列丢弃为0；Block rotation_drop/read_failed/map_full均0，但unmatched累计524未归因，不能称完整无损覆盖。Scheduler unmatched在CPU压力下明显增加，包含没有wakeup的普通切换，不等于唤醒样本丢失计数。

**CPU、IO、网络三条规则的正向WARNING及WARNING→恢复均已通过合成自动化测试；本轮没有任何一条完成实机正向WARNING验证。** 已完成真实指标/同窗证据、CPU瞬时高值抑制、IO不满足联合条件/低质量UNKNOWN、RST单信号UNKNOWN及弱线索消失验证。

## 短时资源对照（非完整eBPF开销评测）

| 25秒空闲组 | Agent单核CPU | RSS前/后 | Threads | Map fdinfo memlock合计 |
| --- | ---: | --- | ---: | ---: |
| Scheduler开启，Block/TCP关闭 | 0.19693% | 1700/1700KiB | 1 | 1007616字节 |
| 全部开启 | 0.27570% | 3288/3288KiB | 1 | 2015232字节 |

Agent CPU=进程utime+stime差/auxv AT_CLKTCK/真实elapsed，约+0.07877个百分点，RSS约+1588KiB；100Hz计数、25秒仅5/7个ticks，非随机单次测量，统计分辨率与噪声很大。Map值是fdinfo记账，不是总resident或程序/内核全部内存；RSS不含全部BPF Map。没有可靠的BPF run_time/jit测量，不能由Agent低CPU推断BPF零开销。该对照关闭整个Block/TCP，不是旧版本和新版本增量比较。

## 复现与下一步

```bash
# 编译/部署到自己的独立目录后；Agent端口须与脚本一致
python3 tools/test_scheduler_latency.py --host user@board --remote-dir /path/to/new-test \
  --idle-only --no-block-tcp --seconds 25 --output build/new-control
python3 tools/test_scheduler_latency.py --host user@board --remote-dir /path/to/new-test \
  --seconds 25 --io-test --network-test --output build/new-enabled
python3 tools/replay_diagnosis.py build/new-enabled/metrics.jsonl \
  --output build/new-replay --screenshot
```

优先后续：分类unmatched（不盲目改键或过滤flush）；安全测试内核支持netem后做隔离网络正重传；在可重复业务负载下校准阈值/验证正向多指标告警；更长配对测量采集开销。不把这些待验证事项写成已验收功能。
