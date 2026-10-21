# 最终收尾：Block flush生命周期与实机CPU诊断闭环

日期：2026-10-20。分支main，基线HEAD `a40132334424cf0e594d64087c2f6d8ae5d2c619`，在保留前五轮未提交修改的工作区执行；没有git add/commit/push。未覆盖原部署、模型或用户文件。

## 1. 历史524次未匹配到底发生在哪里

重新读取 `build/round345_enabled/metrics.jsonl` 累计计数并逐窗差分：

| 旧阶段 | unmatched增量 |
| --- | ---: |
| idle | 1 |
| CPU压力 | 3 |
| CPU恢复 | 0 |
| I/O压力 | 518 |
| I/O恢复 | 1 |
| 正常FIN | 0 |
| RST | 1 |
| 网络恢复 | 0 |

合计524。IO最初三个窗口分别91、247、175（合计513），不是主要集中在Agent刚附加时。旧Map更新失败、容量类错误、stale、字段读取失败、partial/requeue/merge均0；issue_success与matched_final最终均15671。**旧日志没有逐条栈或设备字段，无法对524条历史事件逐条追溯。** 下面是新实验对可复现来源的直接取证，不将假设写成旧事件全部已证明。

## 2. 有界聚合调用栈取证

使用可选 `BLOCK_IO_AUDIT` 构建，直接包含生产BPF处理函数，不复制另一套关联逻辑。正常生产object不包含审查Map或get_stackid调用。独立探针仅15秒；8秒O_EXCL/O_DIRECT/O_DSYNC专用文件负载，单文件32MiB环形上限，位于根ext4块文件系统，空间约26GiB。未改全局ftrace、物理接口、路由、磁盘或系统调度配置。

仅在nomatch时聚合：stack-id、完成/剩余字节、op、rq_flags、磁盘major/minor、是否已记录过该request最终完成。STACK_TRACE最多128项，分类HASH最多1024项，历史final LRU最多8192项；退出后一次性打印分类及栈，不逐事件日志。内核地址和kallsyms仅保存在本地忽略的build中，不随公开文档上传。

真实结果 `build/final_block_audit/resolved_stacks.txt`：

```text
count=518 completed=0 remaining=0 op=1 rq_flags=8320
dev=179:0 read_failed=0 after_final=1
unmatched_total=518 classification_update_errors=0
```

518/518同一类，179:0是mmcblk0整盘身份（不是partition维度）。调用栈核心：

```text
mmc_blk_cqe_complete_rq
  → __blk_mq_end_request
  → mq_flush_data_end_io
  → blk_flush_complete_seq
  → blk_mq_end_request
  → blk_update_request
  → block_rq_complete
```

所有miss均为**已消费过同一request开始时间后再次到来的零字节完成通知**。匹配BSP `block/blk-flush.c` 中，WRITE数据阶段结束先调用mq_flush_data_end_io；flush序列完成时 `blk_flush_restore_request` 恢复bio、清RQF_FLUSH_SEQ，再由blk_mq_end_request产生第二次complete。旧代码看到“本次完成字节==当前剩余字节”就提前delete start，误将数据阶段当成整个逻辑请求最终完成。重复flush通知不是新的一次issue。

这证明了新复现实验中518次miss的来源，与旧524的时序/数量高度一致，是可确认的主要根因；不能补造旧记录中未采集的逐事件证据。

### 已排除/不能完全排除的原因

- 可复现518次不是附加前的请求：均after_final=1，发生在探针启动后新文件负载期间，并有flush回调栈。
- 不是dev/sector关联碰撞：key始终是同一真实request指针；两类raw参数由BSP TP_PROTO确认。
- 不是该复现的partial/merge/requeue、过期删除或Map更新失败；旧计数及新栈证据均不支持这些解释。
- 不把LRU自动驱逐说成已被普遍排除。Map是有界LRU、自动驱逐不精确计数；本实验对518次的after_final与具体调用栈足以解释其来源，但其他负载仍可能出现真实unmatched。
- BPF递归保护或内核通知覆盖无法由用户态计数严格证明绝对无损。启动时已在途请求也仍可产生其他真正miss；保留原始计数和质量降级。

## 3. 最小关联修复及统计语义

固定BSP ARM64生成器增加rq_flags/cmd_flags偏移及RQF_FLUSH_SEQ、REQ_OP_MASK、REQ_OP_WRITE枚举值，仍无BTF/CO-RE。当前偏移：__data_len=40、cmd_flags=24、rq_flags=28；mask=16、op mask=255、WRITE=1。CMake补齐相关BSP头依赖。

当数据阶段 `remaining>0 && completed==remaining && RQF_FLUSH_SEQ && op=WRITE`：

1. 保留原start，不计完成样本。
2. 增加生命周期诊断 `flush_data_complete_deferred`。
3. 等逻辑最终零字节complete查同一start、计算耗时并清理，计一次最终请求。

普通partial继续保留；非WRITE、真正零字节FLUSH请求不套用此延迟处理。字段读失败仍计read_failed、失效关联；不通过吞掉零字节miss或清零计数来“修好”数据。原 `block_unmatched_complete_count`、lookup_fail等分支全部保留。

修复后WRITE flush请求耗时包括数据阶段之后的flush序列等待，更符合既有“首次issue到逻辑最终complete”定义。旧数据对这类请求可能偏短，且错误地产生miss；旧/新分布不能简单作为完全相同口径比较。仍不是应用read/write端到端耗时，也不包含首次issue前的全部排队，不拆分设备与排队时间。

### 真实板端复测

新独立目录部署observer+3个BPF，真实加载附加成功。完整运行含25秒baseline、25秒CPU压力、10秒恢复、25秒IO、10秒恢复。IO写954728448字节，文件空间上限32MiB，结束删除。

```text
issue_success_count=16153
complete_lookup_success_count=16153
block_unmatched_complete_count=0
complete_lookup_fail_count=0
flush_data_complete_deferred=522
map update/full/read_failed/stale/error_complete=0
```

IO阶段16042个已入直方图样本，汇总P50/P95=2048/4096us、avg=1418.449us、max=12360.835us。整个运行有1次Block rotation_drop，所以直方图总样本16152，不隐瞒这一丢弃；对应1个质量不佳窗保守UNKNOWN。IO阶段24窗规则NORMAL、2窗UNKNOWN（坏质量或边界/不足样本），没有IO正向WARNING。新counter与非零工作量证明不是单纯重启计数器后“0 unmatched”。

## 4. CPU规则：先失败，再真实正向验证

规则未修改阈值或生命周期：CPU>90%，wakeup-to-run P95>5000us，每窗>=20样本，连续3个唯一有效同窗区间，端点偏差<=50ms；正常有效窗恢复。三态和5秒新鲜度沿用现有实现。

### 对照尝试（保留未触发记录）

`build/final_cpu_diagnosis/`：25秒基线、25秒8个CPU忙循环+4个nice=0 switch负载（200Hz）、10秒恢复。CPU阶段均值96.43%，但大量快速唤醒使汇总P95只有16us，CPU规则26窗NORMAL、无WARNING。没有降低5000us阈值来制造告警。

### 正向条件与首次运行

为验证真正等待CPU，而不是只有忙循环，使用已有stress-ng，**只调整自身测试进程的nice**，不使用RT策略、不改已有服务、CPU affinity或系统调度参数：

```bash
nice -n -10 stress-ng --cpu 8 --cpu-method loop --timeout 25s --metrics-brief
nice -n 10 stress-ng --switch 4 --switch-freq 200 --timeout 25s --metrics-brief
```

更低调度权重的唤醒任务与高权重CPU负载竞争；这是受控优先级竞争场景，不是通用业务性能保证。负载结束由stress-ng自身timeout退出，程序记录exit=0并核对无遗留。

基线25秒CPU均值0.385%，wakeup-to-run 2605样本，汇总P95=64us。压力阶段**20个CPU WARNING窗口**、3个观察UNKNOWN、6个NORMAL，恢复阶段10窗CPU NORMAL。窗口数/阶段均值受SSH启动和采样缓冲影响：阶段标签按PC接收时刻，可能带起止边界及负载结束后的记录；不把压力阶段平均86.47%伪装成恒定CPU100%。规则只看下面实际源窗口：

| 连续有效窗 | CPU | 样本 | P95 us | 状态 |
| --- | ---: | ---: | ---: | --- |
| 1 | 100% | 841 | 16384 | UNKNOWN观察 |
| 2 | 100% | 1821 | 16384 | UNKNOWN观察 |
| 3 | 100% | 1822 | 16384 | WARNING |

首个WARNING证据（`build/final_fixed_diagnosis/pressure_decisions.json`）：

```text
CPU source window       [15396379768746,15397379755596] ns
Scheduler latency window[15396380833329,15397380823971] ns
端点差约1.065/1.068ms，均小于50ms
usage=100%，P95=16384us，samples=1822，consecutive_high_windows=3
reason=CPU与唤醒到运行P95在对齐窗口内持续超过初始阈值，疑似CPU竞争
```

首个WARNING窗口Scheduler rotation_drop=0，update_failed/map_full/invalid_latency=0。完整运行Scheduler有1次换代丢弃，不能声称所有唤醒均完整覆盖。

### 恢复与UNKNOWN

第一次确认恢复的实际窗口：

```text
CPU window       [15416379785464,15417379786606] ns
Scheduler window [15416380930255,15417380864606] ns
CPU=0.255102%，P95=56.584us，samples=1687
CPU rule=NORMAL，recovery.recovered=true
conditions=CPU利用率未超过阈值/已恢复；唤醒到运行P95未超过阈值/已恢复
```

恢复已经发生在PC标记pressure阶段尾部，不能仅凭阶段名忽略它。其后专门10秒恢复期CPU均值0.850%，P95=64us，10窗CPU NORMAL。**总体诊断可能仍为UNKNOWN**，因为空IO窗/低样本不能判定存储正常；不宣称所有规则均已NORMAL。

IO结束后10个低样本窗口I/O UNKNOWN；过期、available=false、缺失和重连清空由78项自动化测试覆盖。本轮没有物理停止receiver来注入过期，也不把这些单测冒充新的板端故障实验。

### 再现性复测

`build/final_cpu_repeat/`：20秒基线+20秒同配比压力+10秒恢复，原阈值不变，**再次15个CPU WARNING窗口**，恢复期10窗CPU NORMAL。`load_processes.json` 从实际/proc/PID/stat记录CPU负载nice=-10、switch负载nice=10；invocation.json、原始JSONL、决策和工具退出日志均保留。不是只记录命令意图。

## 5. 构建、回归与证据位置

- CMake配置与交叉构建通过，observer=ARM aarch64 ELF；Scheduler/TCP/Block=eBPF ELF，无BTF。固定后的Agent SHA256 `2f46b1127a63fd2eba45ff88558e8b0409c4aa0bf0c623d2d8f5b9d85309df88`，Block `295977d866da9891a8c25dbaefb3ff01b324760a25d156fcc413c2f2fb7beef8`。最终重建与板端实测hash一致。
- 全部78项Dashboard测试通过；5个原生测试全部通过。Block原生测试新增WRITE flush延迟、逻辑最终完成仅计一次、非WRITE/零字节FLUSH不误延迟、字段读失败、真实miss不隐藏断言。
- 全程BPF Map读取失败、MetricQueue丢弃、TCP连接/发送失败均0；Block和Scheduler分别1次直方图换代丢弃已如实记录。CPU规则正向窗口本身无换代丢弃。
- 所有测试进程已退出、专用文件自动删除；旧部署保持原样。独立测试二进制目录保留便于复现，不替换发布部署。

本地忽略的证据：

| 路径 | 内容 |
| --- | --- |
| `build/final_block_audit/` | 修复前聚合审查、kallsyms、解析栈、8秒IO日志 |
| `build/final_cpu_diagnosis/` | 第一组nice相同、未触发CPU告警的真实记录 |
| `build/final_fixed_diagnosis/` | 修复后完整raw JSONL、CPU WARNING/恢复、IO复测、SHA256/退出日志 |
| `build/final_cpu_repeat/` | 第二次正向复测、实际nice及调用参数 |
| `build/final_fixed_replay_v2/` | 当前parser/engine重放一致；CPU WARNING与恢复的GUI**录制数据回放截图** |

截图不是实时桌面截图；真实告警证据是板端TCP原始数据及当时运行的相同DiagnosisEngine输出。GUI是同一批真实记录回放，用于验证显示。恢复截图是CPU规则恢复，总体UNKNOWN仍可能存在。

## 6. 复现命令

先按README配置编译器/内核/依赖与TCP接收地址；本轮用独立15000端口，脚本监听端口必须与Agent一致。部署到新的专用目录，不覆盖用户文件：

```bash
cmake -S . -B build
cmake --build build -j4
# 单独用ARM64 CC编译tools/validation_load.c，部署observer、3个BPF与validation_load。
python3 tools/test_scheduler_latency.py --host user@board --remote-dir /path/to/new-test \
  --seconds 25 --workers 8 --switch-workers 4 --cpu-nice -10 --switch-nice 10 \
  --io-test --output build/new-final-test
python3 tools/replay_diagnosis.py build/new-final-test/metrics.jsonl \
  --output build/new-final-replay --cpu-alert-screenshots
```

审查探针不加入默认CMake target、不部署为常驻功能。需要复查时，在相同Block clang命令中将输入替换成tools/block_audit.bpf.c、输出换成独立block_audit.bpf.o；用ARM64 C++17编译tools/block_audit.cpp，链接现有libbpf/libelf/zlib。然后 `tools/test_block_audit.py --help` 运行有界审查。**修复后重新编译的探针可能不再出现旧栈；修复前object和日志已在本地保留，不为复现故障回滚整个用户工作区。**

## 7. 仍然成立的限制

历史524条未逐条取证；仅可确认可复现主因与修复后该场景0 miss。其他BSP、设备驱动、错误/超时路径、附加前在途请求及LRU驱逐仍可能产生真实miss，原始诊断与UNKNOWN策略不可删除。flush等待超过30秒样本仍会被上限策略拒绝。

分位数是桶上界近似；wakeup-to-run不是全部调度等待，Block不是应用完整I/O。这里只完成一种可重复的**CPU竞争正向闭环**；I/O和网络的强告警仍只有逻辑测试，未作正向实机验收。阈值没有为制造告警而修改，但也没有充分业务校准。没有产品级长期稳定性或完整eBPF内核开销结论。
