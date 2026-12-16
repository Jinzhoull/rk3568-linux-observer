cmake_minimum_required(VERSION 3.16)

# 主工程同时生成 ARM64 observer 和三个独立的 eBPF ELF object。
project(linux_observer VERSION 0.1.0 LANGUAGES CXX)

# 运行时地址及 BPF object 路径均可通过 -D 参数覆盖，便于部署到不同板卡。
set(LINUX_OBSERVER_TCP_SERVER_HOST "127.0.0.1" CACHE STRING
    "TCP metric receiver host used by observer")
set(LINUX_OBSERVER_TCP_SERVER_PORT "5000" CACHE STRING
    "TCP metric receiver port used by observer")
set(LINUX_OBSERVER_SCHED_BPF_OBJECT_PATH "sched_switch.bpf.o" CACHE STRING
    "Runtime path to the scheduler BPF object")
set(LINUX_OBSERVER_TCP_RETRANSMIT_BPF_OBJECT_PATH "tcp_retransmit.bpf.o" CACHE STRING
    "Runtime path to the TCP retransmit BPF object")
set(LINUX_OBSERVER_BLOCK_IO_BPF_OBJECT_PATH "block_io.bpf.o" CACHE STRING
    "Runtime path to the Block IO BPF object")
set(RK3568_KERNEL_SOURCE "$ENV{RK3568_KERNEL_SOURCE}" CACHE PATH
    "RK3568 Linux 5.10.160 kernel source directory")
set(RK3568_KERNEL_OUTPUT "$ENV{RK3568_KERNEL_OUTPUT}" CACHE PATH
    "Prepared RK3568 Linux 5.10.160 kernel output directory")
set(RK3568_ARM64_BPF_DEPS_ROOT "$ENV{RK3568_ARM64_BPF_DEPS_ROOT}" CACHE PATH
    "ARM64 libbpf/libelf/zlib development root")

foreach(required_path
        RK3568_KERNEL_SOURCE
        RK3568_KERNEL_OUTPUT
        RK3568_ARM64_BPF_DEPS_ROOT)
    if(NOT ${required_path})
        message(FATAL_ERROR
            "${required_path} is required. Set it with -D${required_path}=<path> "
            "or the matching environment variable.")
    endif()
endforeach()

# 所有用户态目标统一使用 C++17，关闭编译器私有扩展以保持可移植性。
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_program(CLANG_EXECUTABLE NAMES clang REQUIRED)

if(CMAKE_CROSSCOMPILING)
    # 交叉编译时不能链接主机 libbpf，显式指向 ARM64 依赖根目录。
    set(LIBBPF_INCLUDE_DIRS "${RK3568_ARM64_BPF_DEPS_ROOT}/usr/include")
    set(RK3568_ARM64_LIBRARY_DIR
        "${RK3568_ARM64_BPF_DEPS_ROOT}/usr/lib/aarch64-linux-gnu")
    foreach(library libbpf.a libelf.a libz.a)
        if(NOT EXISTS "${RK3568_ARM64_LIBRARY_DIR}/${library}")
            message(FATAL_ERROR
                "Missing ARM64 dependency: ${RK3568_ARM64_LIBRARY_DIR}/${library}")
        endif()
    endforeach()
else()
    # 本机编译主要用于 Ubuntu receiver 或开发机验证。
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBBPF REQUIRED IMPORTED_TARGET libbpf)
endif()

# 使用宿主机 clang 生成 eBPF ELF，include 来自板端 BSP 和 libbpf 开发目录。
set(SCHED_BPF_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/scheduler/sched_switch.bpf.c)
set(SCHED_BPF_OBJECT ${CMAKE_CURRENT_BINARY_DIR}/sched_switch.bpf.o)

add_custom_command(
    OUTPUT ${SCHED_BPF_OBJECT}
    COMMAND ${CLANG_EXECUTABLE}
        -target bpf
        -D__BPF__
        -D__TARGET_ARCH_arm64
        -D__EXPORTED_HEADERS__
        -O2
        -Wall
        -Werror
        -I${CMAKE_CURRENT_SOURCE_DIR}
        -I${RK3568_KERNEL_OUTPUT}/arch/arm64/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/arch/arm64/include/uapi
        -I${RK3568_KERNEL_OUTPUT}/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/include/uapi
        -I${RK3568_KERNEL_SOURCE}/include
        -I${LIBBPF_INCLUDE_DIRS}
        -c ${SCHED_BPF_SOURCE}
        -o ${SCHED_BPF_OBJECT}
    DEPENDS
        ${SCHED_BPF_SOURCE}
        ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/common/latency_shared.h
    VERBATIM
)

# 三个 BPF target 作为 observer 的构建依赖，确保部署产物版本一致。
add_custom_target(sched_switch_bpf ALL DEPENDS ${SCHED_BPF_OBJECT})

set(TCP_RETRANSMIT_BPF_SOURCE
    ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/tcp/tcp_retransmit.bpf.c)
set(TCP_RETRANSMIT_BPF_OBJECT
    ${CMAKE_CURRENT_BINARY_DIR}/tcp_retransmit.bpf.o)

add_custom_command(
    OUTPUT ${TCP_RETRANSMIT_BPF_OBJECT}
    COMMAND ${CLANG_EXECUTABLE}
        -target bpf
        -D__TARGET_ARCH_arm64
        -D__EXPORTED_HEADERS__
        -O2
        -Wall
        -Werror
        -I${CMAKE_CURRENT_SOURCE_DIR}
        -I${RK3568_KERNEL_OUTPUT}/arch/arm64/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/arch/arm64/include/uapi
        -I${RK3568_KERNEL_OUTPUT}/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/include/uapi
        -I${RK3568_KERNEL_SOURCE}/include
        -I${LIBBPF_INCLUDE_DIRS}
        -c ${TCP_RETRANSMIT_BPF_SOURCE}
        -o ${TCP_RETRANSMIT_BPF_OBJECT}
    DEPENDS ${TCP_RETRANSMIT_BPF_SOURCE} ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/tcp/tcp_counter_shared.h
    VERBATIM
)

add_custom_target(tcp_retransmit_bpf ALL DEPENDS ${TCP_RETRANSMIT_BPF_OBJECT})

set(BLOCK_IO_BPF_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/block/block_io.bpf.c)
set(BLOCK_IO_BPF_OBJECT ${CMAKE_CURRENT_BINARY_DIR}/block_io.bpf.o)

# 用目标ARM64编译器解析固定BSP内部结构。禁止用Ubuntu主机布局代替。
set(RK3568_LAYOUT_COMPILER "${CMAKE_C_COMPILER}" CACHE FILEPATH "ARM64 compiler for BSP request layout")
if(NOT EXISTS "${RK3568_LAYOUT_COMPILER}")
    message(FATAL_ERROR "Set RK3568_LAYOUT_COMPILER to the ARM64 GCC compiler")
endif()
# 普通头文件与内核编译后生成的头文件均参与 request 布局提取。
set(KERNEL_LAYOUT_INCLUDES)
foreach(path
    ${RK3568_KERNEL_SOURCE}/arch/arm64/include
    ${RK3568_KERNEL_OUTPUT}/arch/arm64/include/generated
    ${RK3568_KERNEL_SOURCE}/include ${RK3568_KERNEL_OUTPUT}/include
    ${RK3568_KERNEL_SOURCE}/arch/arm64/include/uapi
    ${RK3568_KERNEL_OUTPUT}/arch/arm64/include/generated/uapi
    ${RK3568_KERNEL_SOURCE}/include/uapi ${RK3568_KERNEL_OUTPUT}/include/generated/uapi)
    list(APPEND KERNEL_LAYOUT_INCLUDES -I${path})
endforeach()
# 先用 ARM64 编译器计算 request 布局，再由 CMake 脚本生成 BPF 所需宏。
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/block_request_layout.h
    COMMAND ${RK3568_LAYOUT_COMPILER} -O2 -S -mgeneral-regs-only -D__KERNEL__
        -include ${RK3568_KERNEL_SOURCE}/include/linux/kconfig.h ${KERNEL_LAYOUT_INCLUDES}
        ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/block/request_layout.c -o ${CMAKE_CURRENT_BINARY_DIR}/request_layout.s
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_BINARY_DIR}/request_layout.s
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/block_request_layout.h
        -P ${CMAKE_CURRENT_SOURCE_DIR}/common/extract_request_layout.cmake
    DEPENDS ebpf/block/request_layout.c common/extract_request_layout.cmake
        ${RK3568_KERNEL_SOURCE}/include/linux/blkdev.h
        ${RK3568_KERNEL_SOURCE}/include/linux/blk_types.h
        ${RK3568_KERNEL_SOURCE}/include/linux/genhd.h
        ${RK3568_KERNEL_OUTPUT}/include/generated/autoconf.h VERBATIM)

add_custom_command(
    OUTPUT ${BLOCK_IO_BPF_OBJECT}
    COMMAND ${CLANG_EXECUTABLE}
        -target bpf
        -D__BPF__
        -D__TARGET_ARCH_arm64
        -D__EXPORTED_HEADERS__
        -O2
        -Wall
        -Werror
        -I${CMAKE_CURRENT_SOURCE_DIR}
        -I${CMAKE_CURRENT_BINARY_DIR}
        -I${RK3568_KERNEL_OUTPUT}/arch/arm64/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/arch/arm64/include/uapi
        -I${RK3568_KERNEL_OUTPUT}/include/generated/uapi
        -I${RK3568_KERNEL_SOURCE}/include/uapi
        -I${RK3568_KERNEL_SOURCE}/include
        -I${LIBBPF_INCLUDE_DIRS}
        -c ${BLOCK_IO_BPF_SOURCE}
        -o ${BLOCK_IO_BPF_OBJECT}
    DEPENDS
        ${BLOCK_IO_BPF_SOURCE}
        ${CMAKE_CURRENT_BINARY_DIR}/block_request_layout.h
        ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/common/latency_shared.h
        ${CMAKE_CURRENT_SOURCE_DIR}/ebpf/block/block_io_stats.h
    VERBATIM
)

add_custom_target(block_io_bpf ALL DEPENDS ${BLOCK_IO_BPF_OBJECT})

# 把 Agent、系统采集器和 BPF 用户态加载器链接到同一个 ARM64 程序。
add_executable(observer
    agent/main.cpp
    agent/collector_manager.cpp
    agent/metrics_aggregator.cpp
    collector/cpu_collector.cpp
    collector/disk_collector.cpp
    collector/memory_collector.cpp
    collector/network_collector.cpp
    collector/process_collector.cpp
    ebpf/block/block_io_bpf.cpp
    ebpf/scheduler/scheduler_bpf.cpp
    ebpf/tcp/tcp_retransmit_bpf.cpp
    agent/event_loop.cpp
    agent/tcp_metric_publisher.cpp
)

# observer 启动时按默认文件名查找同目录中的 BPF object。
add_dependencies(observer sched_switch_bpf tcp_retransmit_bpf block_io_bpf)

target_include_directories(observer
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(observer PRIVATE
    LINUX_OBSERVER_TCP_SERVER_HOST="${LINUX_OBSERVER_TCP_SERVER_HOST}"
    LINUX_OBSERVER_TCP_SERVER_PORT=${LINUX_OBSERVER_TCP_SERVER_PORT}
    LINUX_OBSERVER_SCHED_BPF_OBJECT_PATH="${LINUX_OBSERVER_SCHED_BPF_OBJECT_PATH}"
    LINUX_OBSERVER_TCP_RETRANSMIT_BPF_OBJECT_PATH="${LINUX_OBSERVER_TCP_RETRANSMIT_BPF_OBJECT_PATH}"
    LINUX_OBSERVER_BLOCK_IO_BPF_OBJECT_PATH="${LINUX_OBSERVER_BLOCK_IO_BPF_OBJECT_PATH}"
)

if(CMAKE_CROSSCOMPILING)
    target_include_directories(observer PRIVATE ${LIBBPF_INCLUDE_DIRS})
    target_link_libraries(observer PRIVATE
        "${RK3568_ARM64_LIBRARY_DIR}/libbpf.a"
        "${RK3568_ARM64_LIBRARY_DIR}/libelf.a"
        "${RK3568_ARM64_LIBRARY_DIR}/libz.a"
    )
else()
    target_link_libraries(observer PRIVATE PkgConfig::LIBBPF)
endif()

add_executable(metric_receiver EXCLUDE_FROM_ALL tools/metric_receiver.cpp)
