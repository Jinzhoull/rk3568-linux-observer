# 简历项目描述草稿（只使用已完成能力）

## RK3568 Linux性能监控与eBPF诊断系统

- 面向ARM64/Buildroot/Linux5.10.160，基于C++17、epoll/timerfd/eventfd与有界队列实现单线程监控Agent，复用TCP JSON newline向PyQt5 Dashboard上传系统及内核聚合指标。
- 在无BTF/CO-RE环境中使用传统libbpf；实现TID关联的wakeup-to-run延迟、raw tracepoint request指针关联的Block I/O延迟分布，以及TCP重传/Reset的实际时间窗速率。内核PERCPU双缓冲直方图，用户态计算分桶近似P50/P95/P99，避免逐事件上传。
- 设计源端单调时间窗配对与NORMAL/WARNING/UNKNOWN规则，将CPU+调度延迟、Block P95+样本量+iowait、TCP重传率+RST事件率关联，输出阈值、数据质量和证据，处理重复/过期/缺失与恢复观察。
- 通过有界聚合调用栈定位Block flush数据完成后重复通知导致的提前清理问题，保留request时间戳到逻辑最终完成；板端复测16153次issue与完成匹配、522次flush阶段延迟消费、unmatched为0（不承诺其他负载绝对无损）。
- 使用有界CPU优先级竞争负载，在RK3568以原阈值复现CPU100%、wakeup-to-run P95=16.384ms、连续3窗触发WARNING；负载结束CPU约0.255%、P95约56.584us，规则有效恢复。两轮短测分别得到20和15个WARNING窗口。
- 完成78项Dashboard自动化测试、5组原生C/C++逻辑测试及真实RK3568短时闭环验证；修复后25秒IO阶段采集16042个直方图样本，P95约4096us，保留原始JSONL、决策、聚合调用栈及明确标注的回放截图。Agent保持1线程；不将进程资源占用当成完整内核eBPF开销。

## 面试时必须说明的限制

- 分位数是固定对数桶近似，不是精确排序；Block是首次issue到最终complete，不是完整应用I/O耗时，不拆设备与排队。
- 匹配BSP生成request字段偏移，非跨内核通用；LRU自动驱逐不能精确计数，旧524条无法逐条追溯。已确认复现主因为flush重复完成，修复后当前场景0 miss，不声称全请求无损。
- CPU竞争已完成一种受控nice权重差场景的实机正向触发/恢复及重复验证；I/O与网络强告警仍仅逻辑测试。本内核NET_SCHED关闭，未做网络丢包正向注入。详见[最终收尾报告](final_block_and_cpu_validation.md)。
- RST/重传是系统级事件，不证明同一连接或确定物理丢包原因。初始阈值没有充分业务校准。
- 短时Agent CPU和RSS不是eBPF内核总开销，也不能证明长时间稳定性。旧Phase10和AI业务结果不能冒充本次未提交版本测试。
