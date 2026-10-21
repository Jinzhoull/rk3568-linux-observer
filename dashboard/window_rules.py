"""诊断引擎的轻量窗口状态工具，不创建第二个规则引擎或线程。"""

def window_of(metric):
    if metric is None:
        return None
    start, end = metric.data.get("window_start_ns"), metric.data.get("window_end_ns")
    return (start, end) if isinstance(start, int) and isinstance(end, int) and 0 < start < end else None


def aligned(first, second, tolerance_ns):
    a, b = window_of(first), window_of(second)
    return bool(a and b and abs(a[0]-b[0]) <= tolerance_ns and abs(a[1]-b[1]) <= tolerance_ns)


class WindowGate:
    """只消费独立、相邻窗口。UNKNOWN不推进恢复；恢复需要若干有效正常窗口。"""

    def __init__(self, high_windows, recovery_windows, tolerance_ns):
        self.high_windows, self.recovery_windows, self.tolerance_ns = high_windows, recovery_windows, tolerance_ns
        self.last = None
        self.high = self.low = 0
        self.warning = False
        self.last_signal = None
        self.invalidated = False
        self.cached = ("UNKNOWN", "等待窗口", False)

    def unavailable(self):
        self.high = self.low = 0
        self.invalidated = True
        # 不把既有WARNING标志当成已经恢复；只保留供下一次有效正常窗口解释。

    def consume(self, window, signal):
        if self.last == window:
            if self.invalidated:
                return "UNKNOWN", "当前窗口已失效，等待新的有效窗口", False
            if self.last_signal != signal:
                self.unavailable()
                return "UNKNOWN", "同一窗口证据发生冲突", False
            return self.cached
        if self.last and window[1] <= self.last[1]:
            return "UNKNOWN", "乱序窗口不推进状态", False
        if self.last and abs(window[0]-self.last[1]) > self.tolerance_ns:
            self.unavailable()
        self.last, self.last_signal = window, signal
        self.invalidated = False
        recovered = False
        if signal == "high":
            self.high += 1
            self.low = 0
            if self.high >= self.high_windows:
                self.warning = True
                status, reason = "WARNING", "多项证据持续满足异常条件"
            else:
                status, reason = "UNKNOWN", "异常观察 {}/{} 个有效窗口".format(self.high, self.high_windows)
        elif signal == "normal":
            self.high = 0
            self.low += 1
            if self.warning and self.low < self.recovery_windows:
                status, reason = "UNKNOWN", "恢复观察 {}/{} 个有效正常窗口".format(self.low, self.recovery_windows)
            else:
                recovered, self.warning = self.warning, False
                status, reason = "NORMAL", "异常联合条件已恢复" if recovered else "有效窗口未满足异常联合条件"
        else:
            self.unavailable()
            status, reason = "UNKNOWN", "仅有单项异常信号，证据不足"
        self.cached = status, reason, recovered
        return self.cached
