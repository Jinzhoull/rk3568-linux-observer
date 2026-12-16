# QThread 内运行 TCP Server，把字节流按换行拆成完整 JSON，再通过 Qt 信号交给 GUI。
"""Dashboard 是 TCP Server；单个 QThread 接收数据，Qt 信号交给 GUI。"""

import socket
import threading

from PyQt5.QtCore import QThread, pyqtSignal

try:
    from .metric_parser import MetricParseError, parse_metric
except ImportError:  # 支持 python3 dashboard/main.py 的脚本运行方式。
    from metric_parser import MetricParseError, parse_metric


class TcpMetricServer(QThread):
    """只接收一台 Observer；断线后返回 accept，不要求重新启动窗口。"""

    metrics_received = pyqtSignal(object)  # 本次 recv 的有效指标与同源失效通知。
    connection_changed = pyqtSignal(bool, str)
    error_occurred = pyqtSignal(str)
    MAX_LINE_BYTES = 1024 * 1024  # 防止永不发送换行的连接无限占用内存。

    # 保存监听配置与退出标志，实际 socket 由 run 创建。
    def __init__(self, host="0.0.0.0", port=5000, parent=None):
        super().__init__(parent)
        self.host = host
        self.port = port
        self.bound_port = None  # port=0 时便于测试使用系统分配的空闲端口。
        # 累计解析失败的行数，用于状态栏提示。
        self.invalid_line_count = 0
        self._stop = threading.Event()

    def stop(self):
        """线程安全地请求退出；recv/accept 超时保证线程很快检查到标志。"""
        self._stop.set()

    def run(self):
        """所有 socket 都在线程内部创建、使用和关闭，GUI 不直接操作 fd。"""
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
                listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                listener.bind((self.host, self.port))
                listener.listen(4)
                listener.settimeout(0.2)
                self.bound_port = listener.getsockname()[1]
                self.connection_changed.emit(False, "监听 {}:{}，等待 RK3568".format(
                    self.host, self.bound_port))
                while not self._stop.is_set():
                    try:
                        client, address = listener.accept()
                    except socket.timeout:
                        continue
                    with client:
                        client.settimeout(0.2)
                        self.connection_changed.emit(True, "已连接 {}:{}".format(*address))
                        try:
                            self._receive(client)
                        except (OSError, ValueError) as error:
                            if not self._stop.is_set():
                                self.error_occurred.emit("连接中断: {}".format(error))
                    if not self._stop.is_set():
                        self.connection_changed.emit(False, "连接断开，重新等待 RK3568")
        except OSError as error:
            # 例如端口被旧 metric_receiver 占用；显示清晰错误，不让窗口崩溃。
            self.error_occurred.emit("TCP Server 无法运行: {}".format(error))
        finally:
            self.connection_changed.emit(False, "TCP Server 已停止")

    def _receive(self, client):
        """字节缓冲处理粘包和半包；仅在完整一行时解码 UTF-8。"""
        pending = bytearray()
        while not self._stop.is_set():
            try:
                chunk = client.recv(65536)
            except socket.timeout:
                continue
            if not chunk:
                return  # EOF；未结束的半行属于当前连接，不带到下一连接。
            # 把本次字节追加到当前连接的残留缓冲区；未遇到换行的后缀留到下次 recv。
            pending.extend(chunk)
            # 本次 recv 中解析出的有效数据及可定位来源的失效通知。
            batch = []
            last_error = None
            while True:
                end = pending.find(b"\n")
                if end < 0:
                    break
                if end > self.MAX_LINE_BYTES:
                    raise ValueError("JSON 行超过 1 MiB")
                line = bytes(pending[:end])
                # 删掉已取出的整行及换行符，循环继续提取本次粘在一起的后续行。
                del pending[:end + 1]
                if not line.strip():
                    continue
                try:
                    batch.append(parse_metric(line.decode("utf-8")))
                except (MetricParseError, UnicodeError) as error:
                    self.invalid_line_count += 1
                    last_error = str(error)
                    # 不改变线上协议。已识别来源的坏样本转为 PC 内部失效通知，
                    # 防止上一条有效值继续参与判断；未知来源坏行只计数并跳过。
                    invalid_metric = getattr(error, "invalid_metric", None)
                    if invalid_metric is not None:
                        batch.append(invalid_metric)
            if batch:
                self.metrics_received.emit(batch)
            if last_error:
                # 同一 recv 的坏行合并报错，避免 UI 被大量错误消息淹没。
                self.error_occurred.emit("已跳过无效数据（累计 {} 行）: {}".format(
                    self.invalid_line_count, last_error))
            if len(pending) > self.MAX_LINE_BYTES:
                raise ValueError("未结束的 JSON 行超过 1 MiB")
