# 解析 GUI/规则参数，创建 Qt 应用和主窗口，进入 GUI 事件循环。
"""Ubuntu 桌面入口：python3 dashboard/main.py；不需要 IDE 托管 GUI。"""

import signal
import sys
import ctypes
import argparse
from pathlib import Path
try:
    from .diagnosis_rules import (IO_P95_WARNING_US,IO_MIN_SAMPLES,IO_WAIT_WARNING_PERCENT,
                                 TCP_RATE_WARNING,TCP_RESET_RATE_WARNING,
                                 CORRELATION_HIGH_WINDOWS,CORRELATION_RECOVERY_WINDOWS)
except ImportError:
    from diagnosis_rules import (IO_P95_WARNING_US,IO_MIN_SAMPLES,IO_WAIT_WARNING_PERCENT,
                                TCP_RATE_WARNING,TCP_RESET_RATE_WARNING,
                                CORRELATION_HIGH_WINDOWS,CORRELATION_RECOVERY_WINDOWS)


def prepare_qt_runtime():
    """支持无 sudo 环境下的可选 Qt 运行库；常规桌面安装会直接用系统库。"""
    # PyQt5 的 xcb 插件依赖此 SONAME；显式加载虚拟环境中的副本，
    # 动态链接器即可解析后续插件依赖，不必改动系统 lib 或 LD_LIBRARY_PATH。
    local_library = Path(sys.prefix) / "qt-runtime/usr/lib/x86_64-linux-gnu/libxcb-xinerama.so.0"
    if local_library.is_file():
        ctypes.CDLL(str(local_library), mode=ctypes.RTLD_GLOBAL)


# 解析监听参数与诊断阈值，启动 Qt 事件循环并返回退出码。
def main():
    parser = argparse.ArgumentParser(description="RK3568性能诊断Dashboard（阈值为待校准初始值）")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=5000)
    parser.add_argument("--cpu-threshold", type=float, default=90.0)
    parser.add_argument("--wakeup-p95-us", type=float, default=5000.0)
    parser.add_argument("--wakeup-min-samples", type=int, default=20)
    parser.add_argument("--cpu-sustain-windows", type=int, default=3)
    for option,default,kind in (
            ("io-p95-us",IO_P95_WARNING_US,float), ("io-min-samples",IO_MIN_SAMPLES,int),
            ("io-iowait-percent",IO_WAIT_WARNING_PERCENT,float),
            ("io-sustain-windows",CORRELATION_HIGH_WINDOWS,int),
            ("network-retransmit-rate",TCP_RATE_WARNING,float),
            ("network-reset-rate",TCP_RESET_RATE_WARNING,float),
            ("network-sustain-windows",CORRELATION_HIGH_WINDOWS,int),
            ("recovery-windows",CORRELATION_RECOVERY_WINDOWS,int)):
        parser.add_argument("--"+option,type=kind,default=default)
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("port必须在0..65535之间")
    try:
        prepare_qt_runtime()
    except OSError as error:
        print("本地 Qt 运行库无法加载：{}".format(error), file=sys.stderr)
        return 1
    try:
        from PyQt5.QtCore import QTimer
        from PyQt5.QtWidgets import QApplication
        try:
            from .dashboard import Dashboard
        except ImportError:
            from dashboard import Dashboard
    except ImportError as error:
        print("缺少 Dashboard 依赖：{}\n请执行 python3 -m pip install -r dashboard/requirements.txt".format(
            error), file=sys.stderr)
        return 1

    app = QApplication(sys.argv)
    app.setApplicationName("linux_observer Dashboard")
    app.setStyle("Fusion")
    try:
        window = Dashboard(args.host, args.port, dict(
            cpu_threshold=args.cpu_threshold, latency_p95_us=args.wakeup_p95_us,
            min_latency_samples=args.wakeup_min_samples,cpu_sustain_windows=args.cpu_sustain_windows,
            io_p95_us=args.io_p95_us,io_min_samples=args.io_min_samples,io_iowait_percent=args.io_iowait_percent,
            io_sustain_windows=args.io_sustain_windows,network_retransmit_rate=args.network_retransmit_rate,
            network_reset_rate=args.network_reset_rate,network_sustain_windows=args.network_sustain_windows,
            recovery_windows=args.recovery_windows))
    except ValueError as error:
        parser.error(str(error))
    # 终端 Ctrl+C 与点击关闭按钮走同一路径，确保 socket 线程被回收。
    signal.signal(signal.SIGINT, lambda *_: window.close())
    signal.signal(signal.SIGTERM, lambda *_: window.close())
    heartbeat = QTimer()
    heartbeat.timeout.connect(lambda: None)
    heartbeat.start(200)  # 让 Python 定期拿到控制权处理终端信号。
    window.show()
    return app.exec_()


if __name__ == "__main__":
    sys.exit(main())
