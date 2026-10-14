# PROJECT2_CODEX_GUIDE.md

# 基于 eBPF 的 RK3568 Linux 实时性能监控与故障诊断系统

## 1. 项目目标

开发一个运行于 RK3568 平台的 Linux 性能监控与故障诊断系统。

核心目标：

-   Linux 系统指标采集
-   事件驱动监控框架
-   轻量级 Agent 数据传输
-   eBPF 内核事件分析
-   性能问题定位

最终用于分析 RK3568 AI 视频系统中的性能瓶颈。

## 2. 开发原则

项目采用分阶段开发方式。

不要一次实现全部功能。

每个阶段完成：

1.  明确需求
2.  修改代码
3.  Ubuntu 交叉编译
4.  部署到 RK3568
5.  板端运行测试
6.  记录测试结果

Git原则：

-   开发过程中不要求每个阶段提交 Git。
-   功能开发期间保持代码可运行即可。
-   完成功能模块并稳定测试后再提交。

## 3. 已完成开发阶段

### Phase 1：基础 Collector

实现：

-   CPU Collector
-   Memory Collector

### Phase 2：系统指标扩展

增加：

-   Disk Collector
-   Network Collector
-   Process Collector

### Phase 3：EventLoop

增加：

-   epoll
-   timerfd
-   eventfd

### Phase 4：数据流水线

增加：

-   Metric统一数据结构
-   bounded queue
-   Aggregator

### Phase 5：轻量级远程通信

使用：

-   TCP Socket（主要方案）
-   换行分隔的 JSON 指标消息

不使用：

-   gRPC
-   Protobuf

原因：

项目定位为嵌入式 Linux 性能监控系统，RK3568 使用 Buildroot
环境，需要降低依赖复杂度。

架构：

RK3568 Agent

EventLoop → CollectorManager → MetricQueue → Aggregator → TCP Publisher

Ubuntu Dashboard / metric_receiver

Dashboard 作为 TCP Server 接收数据，通过 PyQt5 展示和固定规则诊断；
metric_receiver 保留为轻量命令行接收工具。

第一版通信格式：

使用简单 JSON 文本格式。

### Phase 6：eBPF分析

Scheduler：

-   sched_switch

统计全局及每 CPU 的上下文切换次数。

TCP：

-   tcp_retransmit_skb

按周期统计 TCP 重传次数。

Block IO：

-   block_rq_issue
-   block_rq_complete

按周期统计 I/O 次数、平均延迟和最大延迟。

RK3568 目标内核为 Linux 5.10.160。eBPF 模块采用固定 tracepoint
格式和传统 libbpf 加载方式，不使用 CO-RE、BTF、`vmlinux.h` 或 skeleton。

### 后续已完成的工程验证

- Scheduler 高频事件已优化为 map 周期统计。
- TCP 重传与 Block IO 延迟均已接入 Metric Pipeline。
- 稳定性整理与短时回归已完成；长时间稳定性仍需专项验证。
- PC Dashboard 与固定规则诊断已实现。
- 真实 RK3568 AI 视频单路、四路 Mosaic 与 Dashboard 断连恢复已测试，参见 [业务测试报告](AI_Workload_Test_Report.md)。

## 4. Codex 工作要求

1.  严格按照当前阶段开发，不提前实现后续功能。

2.  修改代码前先分析现有工程结构。

3.  保持代码模块化。

4.  每完成一个阶段，需要提供：

-   修改内容
-   编译结果
-   测试结果
-   遗留问题
-   当前架构变化

Git：

开发阶段：

-   不强制提交。

稳定版本：

-   完成功能验证后统一提交。

示例：

collector-basic-v1

event-loop-v1

tcp-transport-v1

ebpf-scheduler-v1

## 5. 开发流程

需求确认

↓

Codex 修改代码

↓

Ubuntu 交叉编译

↓

scp 部署 RK3568

↓

开发板运行测试

↓

问题修复

↓

功能稳定后 Git 提交
