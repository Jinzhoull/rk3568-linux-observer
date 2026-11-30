/*
 * 内核与用户态共享的三个 TCP 累计字段：重传、发送 RST、接收 RST。
 */
#pragma once
#include <linux/types.h>
struct tcp_counter_value { __u64 retransmit, reset_sent, reset_received; };
