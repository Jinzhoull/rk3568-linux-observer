# TCP累计计数、速率和Reset验证（第四轮）

2026-10-20，main / a401323上的未提交工作区；本轮真实ARM64加载和短测，非历史Phase10结果。

## 内核能力与实现

RK3568 Linux5.10.160实查存在 `tcp_retransmit_skb`、`tcp_send_reset`、`tcp_receive_reset` 和 `sock/inet_sock_set_state`。本轮选择前3项，不做全连接状态机。程序不解析不必要的context字段，不引入BTF/CO-RE。`PERCPU_ARRAY`单key、value=3个u64/24字节，分别累计重传、发RST、收RST；用户态同时保留分CPU和cpu=-1总计。

重传事件是内核retransmit tracepoint计数，不是网络丢包原因；发送/接收RST与普通FIN、状态转换不同。RST可能由应用主动中断、对端行为等产生，不能直接等同物理网络故障；loopback双方均在本机，一个重置可计两个事件。指标是系统全局范围，不能证明重传与RST来自同一连接，更不是唯一连接数。

传统libbpf必需挂载重传；Reset挂载可选，两方向均成功才标记reset_available=true。Reset失败不停止基础重传；依赖Reset的强网络规则UNKNOWN。

## 速率与时间窗

`rate = (current - previous) / actual_elapsed_seconds`，时间为同一板端CLOCK_MONOTONIC纳秒。首次没有前值、任一计数回退、间隔<=0或>5秒时rate_valid=false，rate=null且有原因；下一有效采样重新建立基线。Map读取失败发available=false且不更新基线；之后只在实际间隔合理时计算。总计若任一CPU回退，不允许其他CPU的增长掩盖回退。求和溢出标无效。

原 `tcp_retransmit_stats` 保留retransmit_count周期差分，增加retransmit_total、reset_sent/received_total、reset_sent/received_count、实际elapsed_seconds、events/s速率、rate_valid/reason、reset_available及源窗口。首次消息可能没有源区间（start=0），但速率必为null。成功读取基线后窗口才有效。

这是相邻读取快照之间的统计速率，不是任意事件精确时间戳序列；per-CPU及各字段读取存在很小的先后偏差，未做全CPU原子冻结。Dashboard校验单位、窗口长度、delta与速率的一致性，展示次/秒及源窗口。不得将per-CPU与总计再次相加。

## 自动化与真实测试

纯C++测试验证0.5/1/3秒间隔、首次、回退、超时/倒退；Dashboard测试验证无效/null、Reset不可用、两证据联合、持续2窗、重复/乱序/缺口、过期和2窗恢复。

本轮独立目录部署，BPF真实加载成功；全程116个总计窗口（115个有效速率窗，首个first_sample/null），无解析/Map读/上传错误，retransmit_total始终0。**已验证零值真实采集和速率格式，未验证实机正重传速率。**

独立有界loopback连接工具（5秒、约20连接/秒）：

| 测试 | 工具连接数 | 新增send_reset | 新增receive_reset | 重传 | 规则 |
| --- | ---: | ---: | ---: | ---: | --- |
| 正常shutdown/FIN | 100 | 0 | 0 | 0 | NORMAL |
| SO_LINGER(1,0)强制关闭 | 100 | 100 | 100 | 0 | 6个观测窗UNKNOWN，只有RST证据 |
| 结束后约5秒 | 0 | 0 | 0 | 0 | 5窗NORMAL |

RST阶段每秒send+receive事件速率峰值40.0018 events/s；阶段6个窗口包含起止边界，并非精确6秒负载。回落为NORMAL是弱线索消失，不是正向WARNING的实机恢复验收。

实查CONFIG_NET_NS=y、VETH=y，但**CONFIG_NET_SCHED未启用**，无法用现内核安全运行tc netem。没有改物理NIC、路由、已有连接或防火墙，未尝试高风险丢包注入。真实“重传+RST持续异常”正向告警尚未验证，阈值也未作充分业务校准。

原始证据：本地 `build/round345_enabled/{metrics.jsonl,fin_load.log,rst_load.log,observer.log,summary.json}`；最终规则代码重放在 `build/round345_final_replay_v3/`。环境文件含实际部署信息，仅本地留存。复现脚本及部署前提见Block报告。
