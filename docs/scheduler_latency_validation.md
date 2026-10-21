# Wakeup-to-run 调度延迟：实现与短时验证

## 范围与环境

2026-10-20，在HEAD `a401323`及保留的第一轮未提交修改上实现并测试。本报告对应工作区代码，尚未形成新的Git提交。

- RK3568，4×Cortex-A55，ARM64，Linux 5.10.160。
- 实读配置：BPF/BPF_SYSCALL/BPF_EVENTS/TRACEPOINTS/PERF_EVENTS可用；BPF JIT、kprobes、BTF未开启，无`/sys/kernel/btf/vmlinux`。
- 固定Tracepoint ABI；传统libbpf 0.5.0、Clang/LLVM 10、GCC ARM64 10.3.1；不使用CO-RE/skeleton。
- 已读取板端wakeup/wakeup_new/switch/exit的format，并以编译期offset断言校核TID字段。
- 部署在独立测试目录，原有Agent及三个BPF object未覆盖；独立接收端口15000，无其他业务负载。

本次25秒对照实际使用的产物SHA-256：

```text
observer:           27156000c460098e897158ca4371dd361eafa6f7c148f9110b1ce99ef1479ede
sched_switch.bpf.o: 866791b37354a0114aeef48daf1f43204ffa2e98b3b8bb0225526512034f3a24
```

## 事件关联与边界

1. `sched_wakeup`及`sched_wakeup_new`的`pid`是目标任务TID；不是公共头部的唤醒者`common_pid`。
2. HASH `wake_starts`保存TID→单调时间ns，容量8192，NOEXIST保留最早记录；重复、更新失败和容量不足有累计诊断计数。
3. `sched_switch.next_pid`匹配后删除记录。按实际开始/运行时间计算延迟，超过30秒或时间倒退的记录丢弃并计数。
4. `sched_process_exit`清理残留。新唤醒遇到超过30秒的旧记录时替换，避免永久沿用过老时间。
5. 必须过滤已经运行任务的唤醒：self wake直接跳过；切出任务仍有未消费记录时清理。否则会把运行/睡眠时间算成等待。
6. 未匹配switch常见于普通抢占后再次运行，不能将`unmatched`解释为丢失同样数量的唤醒事件。

这是“唤醒到运行延迟”，不是所有runqueue等待，不覆盖所有抢占重排队，也不是应用端FPS、推理或完整响应延迟。

预检中出现过约25秒的尾样本。BSP的`try_to_wake_up(current)`等路径证明“已运行任务的唤醒”是必须处理的语义；增加过滤后重新测试，尾值未再出现。没有逐事件保存该旧样本的TID，因此不宣称完全证明该单一样本的因果来源，预检数据不作为最终性能结果。

## 双缓冲与并发

`wake_histograms`是PERCPU_ARRAY，两个槽，每CPU值包含count、sum_ns、max_ns和26个桶。用户态周期换代，不对正在写入的槽执行读后清零。

`wake_inflight`虽然保留该名称，实际是CPU→预留标志的HASH：BPF用NOEXIST非阻塞取得本CPU预留，之后才读取代次并更新本地统计，完成后删除预留。用户态有限重试取得所有CPU预留后，切换代次，再尽快释放预留。所有旧写者已完成，新写者只能进入新槽，旧槽可安全读出及清零。

这里依赖当前BSP的Hash helper内部锁发布/获取顺序，不假定旧解释器的BPF_XADD提供完整内存屏障，也不使用需要BTF描述的`bpf_spin_lock`。切换期间预留失败的样本计入`rotation_drop`；不自旋阻塞调度器。用户态无法完成切换时报告不可用并延期，不清活动槽。晚读窗口仍带自己的起止时间，不与本轮CPU强行关联。

根据运行时fdinfo，新增加的五个Map的memlock合计约980KiB（其中时间表644KiB、预留表324KiB、其余各4KiB），不包含旧switch计数Map和程序本身；不能用Agent RSS代表内核Map内存。预留表目前容量4096，后续可评估按possible CPU数设置容量，但本轮没有扩大到通用资源调优。

## 分桶与Metric

- 微秒桶上界：`1,2,4,...,2^24,30000000`。用`ceil(ns/1000)`分桶：第一桶包含0到1us，其余为左开右闭，最后一桶到30秒。
- count和sum/max/直方图来自同一个冻结窗口；平均值使用ns求和后除count再换算us。
- P50/P95/P99采用nearest-rank，找到累计数达到`ceil(q×N)`的桶，以桶上界估计，并以实际max封顶。它们是近似值，不是原始样本的精确分位数。
- 空窗口count=0、直方图全零，avg/P50/P95/P99/max均为JSON null，不伪装为零延迟。
- 新类型`scheduler_latency`沿用JSON newline、timestamp和available；字段包括sample_count、histogram、bucket_upper_bounds_us、avg_us、p50_us、p95_us、p99_us、max_us、unit=us、latency_kind=wakeup_to_run及累计诊断计数。
- CPU和延迟消息增加可选`window_start_ns/window_end_ns`（板端CLOCK_MONOTONIC纳秒），没有重新设计封包方式。
- Dashboard显示样本数、P50/P95及us单位；无样本、不可用、过期分别明确显示。

## CPU竞争规则

默认初始值：CPU>90%、P95>5000us、每窗至少20个延迟样本、连续3个独立且相邻的对齐窗口。CPU与延迟起止边界偏差均须≤50ms。仍保留至少3个Scheduler历史样本的预热行为，但切换次数不再触发CPU竞争。

重复evaluate/窗口不会增加连续计数；窗口缺口、样本不足、数据失效和重连会中断或重置。没有共同窗口则UNKNOWN，不降级到“CPU高就认定竞争”。CPU或P95恢复时说明已经不满足的条件。没有新增通用告警状态机或网络/存储滞回。

阈值是可配置、尚未充分校准的初始值：

```bash
python3 dashboard/main.py --port 15000 --cpu-threshold 90 \
  --wakeup-p95-us 5000 --wakeup-min-samples 20 --cpu-sustain-windows 3
```

规则输出实际CPU、P95、样本数、两个采样区间、连续窗口数、初始阈值和有效性证据。窗口并非内核与`/proc`原子联合快照；50ms是允许的端点偏差，不是已证明的测量误差上界。

## 构建和单元测试

使用README的RK3568交叉配置，然后：

```bash
cmake --build build -j4
gcc -std=c11 -O2 -Wall -Wextra -Werror -Itests/bpf_mock -I. \
  tests/test_scheduler_correlation.c -o build/test_scheduler_correlation
./build/test_scheduler_correlation
g++ -std=c++17 -O2 -Wall -Wextra -Werror -I. \
  tests/test_wakeup_latency.cpp -o build/test_wakeup_latency
./build/test_wakeup_latency
QT_QPA_PLATFORM=offscreen .venv/bin/python -m unittest discover -s dashboard/tests -v
```

- ARM64 Agent与三个eBPF ELF构建通过；Scheduler object没有.BTF/.BTF.ext。
- 两个原生测试通过：直接执行生产BPF处理函数的mock helper测试覆盖重复、跨CPU、退出、已运行唤醒、Map满、预留竞争和换代；C++测试覆盖桶边界、已知分布、空样本、不混窗与无效统计。
- 48项Python测试通过（第一轮36项保留，CPU相关夹具补充延迟/区间；本轮新增12项），包括三窗口持续性、重复/乱序/缺口、同窗、缺失、阈值、显示单位和恢复。
- mock不是verifier测试；真正加载由板端另行验证。

## 真实板端对照

复现工具（需要先按对应端口构建并部署到独立目录）：

```bash
python3 tools/test_scheduler_latency.py \
  --host user@192.168.x.x --remote-dir /path/to/test-deployment \
  --port 15000 --seconds 25 --workers 8 --output build/new-validation
```

工具等待真实Agent TCP连接；压力为`stress-ng --cpu 8 --cpu-method loop --timeout 25s --metrics-brief`，随后恢复10秒。CPU占比不在工具中模拟。接收窗口包含少量启动/阶段边界数据，实际每个25秒阶段收到26个周期；不是预热后严格25个稳态周期。

| 阶段 | 接收时长 | 整机CPU均值 | 延迟样本 | 加权avg us | 合并直方图P50 / P95 us | 最大观测us |
| --- | --- | ---: | ---: | ---: | --- | ---: |
| Idle | 约25s | 0.2215% | 2402 | 21.423 | 16 / 64 | 126.292 |
| CPU压力 | 约25s | 96.4278% | 2646 | 139.672 | 8 / 64 | 16841.418 |
| 恢复 | 约10s | 1.5980% | 1286 | 29.880 | 32 / 128 | 1184.167 |

合并分位数是离线把该阶段各周期直方图相加后计算的统计摘要，不是生产规则混合窗口。压力阶段低延迟样本比例也改变，不能宣称各分位数都随CPU单调增加。

生产规则使用每窗P95：空闲窗口P95均值63.239us；压力778.640us（窗口最大15600.377us）；恢复76.8us。压力下未连续三窗超过5000us，实际CPU规则WARNING=0。恢复阶段CPU规则10窗均NORMAL。首次预热4窗UNKNOWN；压力1窗UNKNOWN，没有把观察期冒充正常。

Agent进程单核基准CPU约0.198% / 0.276% / 0.195%；三阶段快照RSS均3284KiB、Threads=1。CPU统计由目标auxv的AT_CLKTCK=100及/proc tick差计算。短窗口tick粒度较粗，此值不是新增功能的独立开销，也不包括全部内核BPF执行开销；没有做严格功能关闭/开启A/B或长期泄漏验收。

运行期间Map读取错误、Scheduler队列丢弃、JSON解析错误及上传错误均为0。新增诊断终值：duplicate=0、update_failed=0、map_full=0、invalid_latency=0、rotation_drop=0、running_wakeup=7。unmatched=11298主要包括无wakeup的抢占后运行，不作为丢失数。

原始证据在`build/round2_validation_corrected/`：`environment.txt`（实际产物hash）、`metrics.jsonl`、`summary.json`、三阶段`*_decisions.json`、`observer.log`及`stress.log`。该目录按.gitignore不提交，不应在没有原始证据的情况下扩大报告结论。早期预检输出保留在其他round2_validation目录，不能与本表混用。

另完成8秒真实板端→TCP→Qt Widget的offscreen联调：接收112条Metric，末次样本83，P50=32.000us、P95=57.750us，CPU规则NORMAL，GUI接收线程正常回收；这不是人工桌面截图验收。

测试结束通过进程检查确认Observer与stress-ng均已退出，无遗留压力。没有修改内核配置、调度策略、已有服务或其他eBPF模块。

## 能证明和不能证明的结论

可证明：当前工作区代码能在目标内核加载；可读取并传输真实wakeup-to-run直方图；单位/空样本语义正确；CPU高而P95未持续越阈值时不会直接误报竞争；短时恢复有效。

尚不能证明：真实业务正向CPU竞争告警、通用最优阈值、所有runqueue等待覆盖、端到端应用延迟、长期稳定性、精确分位数或完整内核开销。真正WARNING触发与条件恢复目前由确定性单元测试验证，不冒充板端正向告警实测。
