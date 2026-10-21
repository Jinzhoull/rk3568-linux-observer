/* 只用于短时审查：直接包含同一生产处理函数，不复制第二套关联逻辑。 */
#define BLOCK_IO_AUDIT
#include "ebpf/block/block_io.bpf.c"
