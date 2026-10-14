"""Ubuntu 桌面入口：python3 dashboard/main.py；不需要 IDE 托管 GUI。"""

import signal
import sys
import ctypes
from pathlib import Path


def prepare_qt_runtime():
    """支持无 sudo 环境下的可选 Qt 运行库；常规桌面安装会直接用系统库。"""
    # PyQt5 的 xcb 插件依赖此 SONAME；显式加载虚拟环境中的副本，
    # 动态链接器即可解析后续插件依赖，不必改动系统 lib 或 LD_LIBRARY_PATH。
    local_library = Path(sys.prefix) / "qt-runtime/usr/lib/x86_64-linux-gnu/libxcb-xinerama.so.0"
    if local_library.is_file():
        ctypes.CDLL(str(local_library), mode=ctypes.RTLD_GLOBAL)


def main():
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
    window = Dashboard()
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
