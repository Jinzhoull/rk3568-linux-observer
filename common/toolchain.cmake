# 为 CMake 指定目标 ARM64 编译器、sysroot 以及交叉编译查找规则。
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# CMake 的 try_compile 子项目也必须看到这些自定义平台变量。
# Keep custom toolchain settings available inside CMake's compiler checks.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    RK3568_TOOLCHAIN_ROOT
    RK3568_TOOLCHAIN_PREFIX
    RK3568_SYSROOT)

set(RK3568_TOOLCHAIN_ROOT "$ENV{RK3568_TOOLCHAIN_ROOT}" CACHE PATH
    "Root of the RK3568 AArch64 GCC toolchain")
set(RK3568_TOOLCHAIN_PREFIX "aarch64-rockchip1031-linux-gnu" CACHE STRING
    "RK3568 cross-compiler executable prefix")
set(RK3568_SYSROOT
    "${RK3568_TOOLCHAIN_ROOT}/aarch64-none-linux-gnu/libc"
    CACHE PATH "RK3568 target sysroot")

if(NOT RK3568_TOOLCHAIN_ROOT)
    message(FATAL_ERROR
        "RK3568_TOOLCHAIN_ROOT is required. Set it with "
        "-DRK3568_TOOLCHAIN_ROOT=<path> or the matching environment variable.")
endif()

# 工具链前缀和 sysroot 均可覆盖，避免绑定某一位开发者的本地目录。
set(CMAKE_C_COMPILER
    "${RK3568_TOOLCHAIN_ROOT}/bin/${RK3568_TOOLCHAIN_PREFIX}-gcc")
set(CMAKE_CXX_COMPILER
    "${RK3568_TOOLCHAIN_ROOT}/bin/${RK3568_TOOLCHAIN_PREFIX}-g++")

if(NOT EXISTS "${CMAKE_CXX_COMPILER}")
    message(FATAL_ERROR "RK3568 C++ compiler not found: ${CMAKE_CXX_COMPILER}")
endif()
if(NOT IS_DIRECTORY "${RK3568_SYSROOT}")
    message(FATAL_ERROR "RK3568 sysroot not found: ${RK3568_SYSROOT}")
endif()

# 库和头文件从目标 sysroot 查找，clang 等构建程序则从宿主机查找。
set(CMAKE_SYSROOT "${RK3568_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
