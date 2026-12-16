# 解析目标编译器输出的布局标记，生成 Block BPF 读取 request 所需的头文件。
# INPUT 是 ARM64 编译器生成的汇编，OUTPUT 是供 Block BPF 使用的 C 头文件。
file(READ "${INPUT}" assembly)
set(definitions "/* Generated from the configured ARM64 BSP; do not edit. */\n#pragma once\n")
foreach(field RQ_DATA_LEN_OFFSET RQ_CMD_FLAGS_OFFSET RQ_FLAGS_OFFSET RQ_DISK_OFFSET DISK_MAJOR_OFFSET DISK_MINOR_OFFSET RQ_FLUSH_SEQ_MASK RQ_OP_MASK RQ_OP_WRITE)
    # 逐项提取十进制偏移和常量，任何缺项都立即停止生成。
    string(REGEX MATCH "${field}=([0-9]+)" matched "${assembly}")
    if(NOT matched)
        message(FATAL_ERROR "Cannot extract ARM64 BSP layout: ${field}")
    endif()
    string(APPEND definitions "#define ${field} ${CMAKE_MATCH_1}\n")
endforeach()
file(WRITE "${OUTPUT}" "${definitions}")
