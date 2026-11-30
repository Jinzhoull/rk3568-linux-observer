/*
 * 声明事件循环持有的三个 fd、外部回调表，以及启动、注册和退出接口。
 */
#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>

// 基于 epoll 的单线程事件循环：timerfd 驱动采集，eventfd 驱动退出，
// 还可通过 add_readable_fd 注册其他可读事件源。
class EventLoop
{
public:
    // 创建 epoll、每秒 timerfd 和非阻塞 stop eventfd。
    EventLoop();
    // 释放所有内核 fd；析构不抛出异常。
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // 将外部可读 fd 加入 epoll，并绑定回调。
    void add_readable_fd(int fd, std::function<void()> callback);
    // 阻塞等待事件；timerfd 到期时调用 timer_callback。
    void run(const std::function<void()>& timer_callback);
    // 向 eventfd 写入退出通知。
    void request_stop() const;
    // 返回 signal handler 可使用的退出 eventfd。
    int stop_event_fd() const;

private:
    int epoll_fd_{-1};
    int timer_fd_{-1};
    int stop_fd_{-1};
    std::uint64_t next_external_token_{3};
    std::unordered_map<std::uint64_t, std::function<void()>> external_callbacks_;
};
