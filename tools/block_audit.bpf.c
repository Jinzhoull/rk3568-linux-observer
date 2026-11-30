/*
 * Block 审查用 BPF 入口；审查构建通过共享 hook 收集请求事件。
 */
/* 只用于短时审查：直接包含同一生产处理函数，不复制第二套关联逻辑。 */
#define BLOCK_IO_AUDIT
#include "ebpf/block/block_io.bpf.c"
