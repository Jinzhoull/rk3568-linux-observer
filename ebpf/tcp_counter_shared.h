#pragma once
#include <linux/types.h>
struct tcp_counter_value { __u64 retransmit, reset_sent, reset_received; };
