#pragma once
#include <linux/types.h>
// 有界聚合分类，不逐事件输出，不向Metric协议增加指标。
struct block_audit_key {
    __s32 stack_id;
    __u32 completed, remaining, op, rq_flags, major, minor, read_failed, after_final, padding;
};
