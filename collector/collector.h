/*
 * 采集器基类：提供虚析构与 collect 接口，各具体采集器维护自己的最近快照。
 */
#pragma once

// 所有系统指标采集器共享的最小接口。
// CollectorManager 只依赖 collect()，因此具体数据来源可以独立演进。
class Collector
{
public:
    // 虚析构保证通过基类指针销毁派生采集器时行为正确。
    virtual ~Collector() = default;

    // 执行一次采样；采样结果由派生类自身保存并通过访问器读取。
    virtual void collect() = 0;
};
