# Block I/O 请求关联与延迟分布（第三轮）

> 以下保留第三轮历史实现/原始结果，不回写数字。最终收尾已通过聚合调用栈定位flush序列重复完成、修复提前清理，并完成真实板端复测；最新结论见[最终收尾报告](final_block_and_cpu_validation.md)。

## 版本与结论范围

2026-10-20，基于 main / `a401323` 的未提交开发工作区。保留前两轮全部修改和旧测试报告；以下是本轮重新构建、加载和短测结果，不是旧Phase9/10结果。原始证据保留在本地忽略的 `build/round345_enabled/`，不要把连接信息随原始文件直接公开。

已实现：可靠得多的 request 生命周期关联、部分完成处理、周期直方图和分位数、Metric/JSON/Dashboard、质量诊断。不是“所有设备和所有请求均精确无损覆盖”；实测仍有 unmatched，见后文。

## BSP核实与关联口径

- RK3568 ARM64 / Buildroot 2021.11 / Linux 5.10.160；clang 10、GCC 10.3.1、传统libbpf 0.5.0。无BTF、CO-RE、kprobes、BPF JIT。
- 普通 `block_rq_issue/complete/format` 没有request指针。相同dev/sector也不是唯一请求，旧组合键不能解决并发同区间和部分完成问题。
- 匹配BSP `include/trace/events/block.h` 的raw参数：issue/requeue/merge `(q,rq)`，complete `(rq,error,nr_bytes)`；通过raw tracepoint获得真实request地址，只作Map键，不上传地址。
- `block/blk-core.c:blk_update_request` 在减少 `__data_len` 之前触发complete。用本次完成字节数和当时剩余字节数识别部分/最终完成。读字段失败或不合理范围会删除关联并计数，不生成假样本。
- `request.__data_len` 偏移由ARM64 GCC对prepared BSP headers求出，本BSP为40。生成器拒绝非ARM64编译器，不使用主机结构布局。板端与prepared配置核对仅编译器可执行名别名不同，内核release均为5.10.160；换BSP必须重新核实。

`block_starts`: LRU_HASH，key=8字节request地址，value=8字节首次issue单调时间，8192项。重复issue及requeue保留最早时间；partial complete保留记录；final complete消费并删除；merge删除被合并掉的请求。超过30秒/时间倒退丢弃；遗留项受LRU容量限制，在再次遇到时清理过期值。**没有独立定时TTL扫描，不能保证遗留项30秒即被主动删除，也不能精确计数LRU自动驱逐。**

诊断包括unmatched complete、update失败/容量类错误、重复issue、partial、requeue、merge、stale、字段读取失败、error complete、换代丢弃。Map full统计的是update返回E2BIG/ENOMEM，不是LRU每次驱逐次数。所有计数均为模块生命周期累计。

指标定义：**已匹配请求的首次issue到最终complete耗时**；包含再次排队时间，不含首次issue之前的全部排队，不等同于设备纯服务时间、应用read/write耗时或完整I/O延迟。请求数不是应用系统调用次数或字节数。

## 同窗统计和JSON

- 与Scheduler共享26个上界桶：1,2,4,...,16777216,30000000 us；纳秒向上取微秒分桶，超过30秒拒绝。
- `block_hist`: PERCPU_ARRAY双槽，每CPU槽保存count、sum_ns、max_ns、26桶；另有epoch ARRAY和busy HASH。
- 用户态预留所有CPU→翻转epoch→释放→读/清空冻结旧槽；事件先预留再读epoch。避免一边读一边清零活跃槽。预留冲突有界重试；冻结槽读/清空失败保留pending状态，下次不混入新槽。并发冲突产生的丢弃显式计数，不能宣称数学上的绝对无损。
- 平均值=sum_ns/count/1000。分位数采用nearest-rank `ceil(N*p/100)`，累计桶找到rank，用该桶上界并clamp至本窗max。P50/P95/P99均是分桶近似，可高估到桶上界（末桶范围更宽），不是精确排序分位数。
- 空窗count=0，avg/P50/P95/P99/max均为null；旧兼容字段avg_latency_us/max_latency_us也为null，不上传虚假0延迟。
- 沿用 `block_io_stats`，增加histogram、sample_count、avg_us/p50_us/p95_us/p99_us/max_us、unit、association、latency_kind、quality_ok、diagnostics_cumulative及源端单调窗口。io_count=sample_count，旧平均/max字段为别名。
- quality_ok保守检查本周期新增加的unmatched/update失败/read失败/stale/error complete/rotation drop。有质量疑点时仍展示已匹配样本，但I/O强规则返回UNKNOWN。诊断快照在hist冻结之后读取，极少量边界事件可能使相邻窗保守失效。

## 自动化证据

- `tests/test_block_correlation.c` 直接运行生产BPF C处理函数的helper替身：两个不同request不碰撞、重复issue、部分完成、重排队、最终清理、合并、容量错误、读失败、过期和分窗。
- `tests/test_metric_statistics.cpp` 与原Scheduler统计测试：已知分布、空样本、损坏桶/计数校验。
- `tests/test_frozen_histogram.cpp`：预留冲突释放、冻结读失败重试、清空失败重试、新旧窗不混合。
- Dashboard新测试覆盖同窗配对、直方图一致性、空值、低样本/坏质量、UI单位和规则。主机helper替身不证明内核verifier/生命周期实机分支全部走通。

## 本轮板端验证

独立部署目录，不覆盖原部署。`observer`为ARM aarch64 ELF，三个object为eBPF ELF，无`.BTF`；raw Block四个程序全部加载/attach，fdinfo确认request map类型9/LRU_HASH、key/value均8、容量8192，直方图类型6/PERCPU_ARRAY、value232、双槽。

先确认测试目录位于根ext4块文件系统，非tmpfs，可用约26GiB。板上没有fio；使用本轮有界测试工具 `validation_load io`，O_EXCL创建自己的新文件，O_DIRECT|O_DSYNC、64KiB写、32MiB环形上限，运行25秒。仅写普通专用文件，结束fsync、close并删除；未写原始设备。工具成功写921763840字节（不是独立占用这么大空间），退出码0，板端确认无残留测试文件或负载进程。

| 场景 | CPU均值 | iowait均值 | 已匹配完成数 | 汇总avg us | 汇总P50/P95 us | max us |
| --- | ---: | ---: | ---: | ---: | --- | ---: |
| 空闲约25秒 | 0.289% | 0% | 15 | 2478.10 | 512 / 11272.917 | 11272.917 |
| Direct/Dsync约25秒 | 2.356% | 6.545% | 15629 | 1468.52 | 2048 / 4096 | 12214.126 |
| IO结束约10秒 | 0.822% | 0% | 3 | 945.39 | 1423.042 / 1423.042 | 1423.042 |

表中分位数由本阶段真实窗口直方图合并后重新计算，**不是每秒P95的平均值，也不是诊断规则使用的单秒分位数**；阶段标签按PC接收阶段分组，边界可能包含跨负载开始/结束的源窗口。空闲仅15个样本，不代表稳健存储基线。

整个运行issue_success=15671、matched_final=15671、unmatched=524。I/O阶段26个采样窗中8个存在新增unmatched，相关规则UNKNOWN；18个有效窗NORMAL。read_failed/stale/update_failed/map_full/error_complete/rotation_drop均为0；Map读失败、队列丢弃和上传失败也为0。

**未匹配的具体来源尚未定位**：可能包括没有对应issue的内部/额外完成通知，不能在没有分类证据时断言全是flush，也不能断言全部是采集丢失。当前已匹配分布是子集，不宣称全请求无损统计。raw指针改进解决旧的字段碰撞，但未匹配覆盖率问题仍值得继续诊断。实机未观察到partial/requeue/merge计数增加，这三条路径仅有主机合成验证。

## 复现

先按README配置交叉工具链及接收地址，并将四份产物和测试工具部署到一个**新建专用目录**。测试工具交叉编译（`CC`须为ARM64 GCC）：

```bash
"$CC" -std=c11 -O2 -Wall -Wextra -Werror tools/validation_load.c -o build/validation_load
python3 tools/test_scheduler_latency.py --host user@board --remote-dir /path/to/new-test \
  --seconds 25 --io-test --network-test --output build/new-validation
```

Agent编译的receiver端口/地址须与脚本监听一致（脚本默认15000）。脚本保留environment、SHA256、fdinfo、原始JSONL、诊断、各负载退出日志和汇总；自身进程用实际exe路径核对后SIGINT退出，不按进程名批量杀进程。
