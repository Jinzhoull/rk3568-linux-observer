/*
 * 原生测试使用的 BPF helper 替身声明，仅为主机测试提供调用入口。
 */
#pragma once
/* 只在本机单元测试的-I路径中生效；生产构建使用真实libbpf头文件。 */
#define SEC(name)
#ifndef __always_inline
#define __always_inline inline __attribute__((always_inline))
#endif
struct bpf_map_def {
    unsigned int type, key_size, value_size, max_entries, map_flags;
};
static void *bpf_map_lookup_elem(const void *map, const void *key);
static long bpf_map_update_elem(const void *map, const void *key, const void *value, __u64 flags);
static long bpf_map_delete_elem(const void *map, const void *key);
static __u64 bpf_ktime_get_ns(void);
static __u64 bpf_get_current_pid_tgid(void);
static __u32 bpf_get_smp_processor_id(void);
#ifdef BPF_BLOCK_TEST
static long bpf_probe_read_kernel(void *destination, __u32 size, const void *source);
#endif
