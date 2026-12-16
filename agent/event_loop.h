/*
 * 单线程事件循环：每秒触发采样，收到退出通知后返回。
 */
#pragma once

#include <functional>

class EventLoop
{
public:
    // 创建 epoll、每秒 timerfd 和非阻塞 stop eventfd。
    EventLoop();
    // 释放所有内核 fd；析构不抛出异常。
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // 等待 timerfd 或退出 eventfd，定时器到期时调用 timer_callback。
    void run(const std::function<void()>& timer_callback);
    // 借出退出 eventfd，供信号处理函数写入。
    int stop_event_fd() const;

private:
    void close_fds() const noexcept;

    // 三个 fd 分别用于汇集就绪事件、每秒通知采样、接收退出通知。-1 表示尚未取得句柄。
    int epoll_fd_{-1};
    int timer_fd_{-1};
    int stop_fd_{-1};
};
