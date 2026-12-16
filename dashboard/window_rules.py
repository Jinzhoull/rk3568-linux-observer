# 窗口辅助函数和连续状态机：只消费新且顺序正确的窗口，重复窗口返回缓存结果。
"""诊断引擎的轻量窗口状态工具，不创建第二个规则引擎或线程。"""

# 返回源端纳秒区间，缺端点或时间倒序时返回 None。
def window_of(metric):
    if metric is None:
        return None
    start = metric.data.get("window_start_ns")
    end = metric.data.get("window_end_ns")
    if not isinstance(start, int) or not isinstance(end, int):
        return None
    if start <= 0 or end <= start:
        return None
    return start, end


# 分别比较两个窗口的起点和终点，两端偏差都应满足 tolerance_ns。
def aligned(first, second, tolerance_ns):
    first_window = window_of(first)
    second_window = window_of(second)
    if first_window is None or second_window is None:
        return False
    start_gap = abs(first_window[0] - second_window[0])
    end_gap = abs(first_window[1] - second_window[1])
    return start_gap <= tolerance_ns and end_gap <= tolerance_ns


class WindowGate:
    """只消费独立、相邻窗口。UNKNOWN不推进恢复；恢复需要若干有效正常窗口。"""

    # 保存连续异常/恢复的窗口数要求和窗口间的纳秒容差。
    def __init__(self, high_windows, recovery_windows, tolerance_ns):
        self.high_windows = high_windows
        self.recovery_windows = recovery_windows
        self.tolerance_ns = tolerance_ns
        # last 保存最后消费的窗口，high/low 分别记录连续异常/正常窗数。
        self.last = None
        self.high = 0
        self.low = 0
        self.warning = False
        # 重复窗口用 last_signal 核对证据，cached 保存上次结论。
        self.last_signal = None
        self.invalidated = False
        self.cached = ("UNKNOWN", "等待窗口", False)

    # 清零连续计数并使当前窗口失效。
    def unavailable(self):
        self.high = 0
        self.low = 0
        self.invalidated = True
        # 不把既有WARNING标志当成已经恢复；只保留供下一次有效正常窗口解释。

    # 输入新窗口和 high/normal/weak 信号，返回状态、说明及是否恢复。
    def consume(self, window, signal):
        # 同一源端窗口再次到来时，核对证据是否一致，不增加连续异常/恢复计数。
        if self.last == window:
            if self.invalidated:
                return "UNKNOWN", "当前窗口已失效，等待新的有效窗口", False
            if self.last_signal != signal:
                self.unavailable()
                return "UNKNOWN", "同一窗口证据发生冲突", False
            return self.cached
        if self.last:
            previous_end = self.last[1]
            if window[1] <= previous_end:
                return "UNKNOWN", "乱序窗口不推进状态", False
            if abs(window[0] - previous_end) > self.tolerance_ns:
                self.unavailable()
        self.last = window
        self.last_signal = signal
        self.invalidated = False
        recovered = False
        # 新窗口证据齐全后，按 high/normal/weak 更新连续计数及告警状态。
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
                recovered = self.warning
                self.warning = False
                status = "NORMAL"
                if recovered:
                    reason = "异常联合条件已恢复"
                else:
                    reason = "有效窗口未满足异常联合条件"
        else:
            self.unavailable()
            status, reason = "UNKNOWN", "仅有单项异常信号，证据不足"
        self.cached = status, reason, recovered
        return self.cached
