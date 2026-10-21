# 本轮原生测试

在项目根目录执行。主机gcc/g++只构建helper替身和纯统计测试，不代表内核verifier已验证；真实板端证据见docs。

先按README完成CMake交叉构建，生成与BSP匹配的 `build/block_request_layout.h`，再运行：

```bash
gcc -std=c11 -O2 -Wall -Wextra -Werror -Itests/bpf_mock -I. tests/test_scheduler_correlation.c -o build/test_scheduler_correlation
gcc -std=c11 -O2 -Wall -Wextra -Werror -Itests/bpf_mock -Ibuild -I. tests/test_block_correlation.c -o build/test_block_correlation
g++ -std=c++17 -O2 -Wall -Wextra -Werror -I. tests/test_wakeup_latency.cpp -o build/test_wakeup_latency
g++ -std=c++17 -O2 -Wall -Wextra -Werror -I. tests/test_metric_statistics.cpp -o build/test_metric_statistics
g++ -std=c++17 -O2 -Wall -Wextra -Werror -I. tests/test_frozen_histogram.cpp -o build/test_frozen_histogram
./build/test_scheduler_correlation
./build/test_block_correlation
./build/test_wakeup_latency
./build/test_metric_statistics
./build/test_frozen_histogram
QT_QPA_PLATFORM=offscreen python3 -m unittest discover -s dashboard/tests -v
```

生产BPF编译必须使用真实libbpf helpers。`tests/bpf_mock`仅在上述原生测试-I路径生效，不可加入BPF生产target。

Block原生测试还覆盖WRITE flush数据阶段保留start、逻辑最终complete只计一次、非WRITE/零字节FLUSH不误延迟、rq_flags读取失败和真实miss不被隐藏。实际flush栈和正向CPU告警见[最终收尾报告](../docs/final_block_and_cpu_validation.md)。

实机复现工具见 `tools/test_scheduler_latency.py --help`；网络只使用自身loopback连接，IO负载仅O_EXCL新文件。`tools/replay_diagnosis.py`重放真实JSONL并可生成标明回放的GUI截图；不能用合成单测夹具或回放截图冒充实时故障注入证据。
