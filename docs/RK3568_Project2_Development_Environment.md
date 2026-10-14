# RK3568 开发环境记录 - 项目二

本文保留已验证的平台和工具链信息。网络地址、账号和工作目录均使用占位示例，使用前按自己的环境替换；不要求采用原开发机的目录或 SSH 配置。

## 1. 开发流程

项目二沿用 RK3568 相关项目统一开发流程：

Ubuntu 20.04 开发机 ↓ C/C++代码开发 ↓ 交叉编译 ARM64程序 ↓
scp传输到RK3568 ↓ 开发板运行测试

## 2. RK3568开发板环境

型号：

Topeet RK3568

SoC：

Rockchip RK3568

CPU：

4 × Cortex-A55

架构：

ARMv8-A / aarch64

RAM：

4GB（实际约3.8Gi）

系统：

Buildroot 2021.11

Kernel：

Linux 5.10.160

Swap：

0

## 3. Ubuntu开发环境

系统：

Ubuntu 20.04

运行环境：

VMware虚拟机

工作目录：

``` bash
/path/to/workspace
```

## 4. 网络配置

### Ubuntu ens33

用途：

VMware NAT联网

IP：

``` text
192.168.x.x/24（示例，替换为 NAT 网络地址）
```

### Ubuntu ens38

用途：

连接RK3568开发板

IP：

``` text
192.168.x.x/24（示例，替换为 Dashboard 所在主机地址）
```

### RK3568

IP：

``` text
192.168.x.x（示例，替换为板卡地址）
```

## 5. SSH连接示例

自行配置板卡账号与认证，不依赖固定 SSH 别名。公开文档不包含密码、密钥或真实连接信息。

``` bash
export RK3568_HOST='user@192.168.x.x'
ssh "$RK3568_HOST"
```

## 6. 编译环境

SDK 根目录（示例变量）：

``` text
<RK3568_SDK_ROOT>
```

工具链：

``` text
gcc-arm-10.3-2021.07-x86_64-aarch64-none-linux-gnu
```

Compiler：

``` text
aarch64-rockchip1031-linux-gnu-gcc

version:
10.3.1
```

CMake：

``` text
3.22.1
```

## 7. 工程编译规范

所有RK3568工程统一使用交叉编译。

正确方式：

``` bash
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=common/toolchain.cmake \
  -DRK3568_TOOLCHAIN_ROOT=/path/to/aarch64-toolchain \
  -DRK3568_KERNEL_SOURCE=/path/to/linux-5.10.160 \
  -DRK3568_KERNEL_OUTPUT=/path/to/linux-5.10.160-prepare \
  -DRK3568_ARM64_BPF_DEPS_ROOT=/path/to/arm64-bpf-deps

cmake --build build -j4
```

禁止：

``` bash
cmake ..
```

原因：

-   Ubuntu默认生成x86_64程序
-   RK3568运行环境为ARM64
-   使用错误编译器会导致ARM64库链接失败

## 8. 程序部署

示例：

``` bash
export TARGET_APP_DIR='/path/to/apps/linux_observer'
scp build/observer build/sched_switch.bpf.o build/tcp_retransmit.bpf.o \
  build/block_io.bpf.o "$RK3568_HOST:$TARGET_APP_DIR/"
```

开发板运行目录：

``` bash
/path/to/apps/linux_observer/
```

运行：

``` bash
cd /path/to/apps/linux_observer

./observer
```

## 9. eBPF运行环境验证

Kernel支持：

``` text
CONFIG_BPF=y
CONFIG_BPF_SYSCALL=y
CONFIG_HAVE_EBPF_JIT=y
CONFIG_BPF_EVENTS=y
```

已验证：

debugfs:

``` text
/sys/kernel/debug
```

tracefs:

``` text
/sys/kernel/debug/tracing
```

Scheduler事件：

``` text
sched_switch
```

TCP事件：

``` text
tcp_retransmit_skb
```

Block IO事件：

``` text
block_rq_issue
block_rq_complete
```

限制：

-   无 /sys/kernel/btf/vmlinux
-   开发板无clang
-   开发板无bpftool

因此：

eBPF程序编译在Ubuntu完成，部署到RK3568运行。
