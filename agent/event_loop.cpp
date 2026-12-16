/*
 * timerfd 驱动采样。SIGINT/SIGTERM 通过 eventfd 唤醒 epoll_wait 并结束循环。
 */
#include "agent/event_loop.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace
{
// 把 fd 同时用作监听对象和返回事件的标识。
void add_to_epoll(int epoll_fd, int watched_fd)
{
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.fd = watched_fd;

    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, watched_fd, &event) == -1) {
        throw std::runtime_error(std::string("epoll_ctl failed: ") + std::strerror(errno));
    }
}

} // namespace

// 创建并注册 epoll、每秒定时器和退出通知 fd。
EventLoop::EventLoop()
{
    try {
        epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ == -1) {
            throw std::runtime_error(std::string("epoll_create1 failed: ") + std::strerror(errno));
        }

        timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        if (timer_fd_ == -1) {
            throw std::runtime_error(std::string("timerfd_create failed: ") + std::strerror(errno));
        }

        stop_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (stop_fd_ == -1) {
            throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
        }
        
        //设置timerfd
        itimerspec timer_spec{};
        timer_spec.it_value.tv_sec = 1;    // 首次等待时间。
        timer_spec.it_interval.tv_sec = 1; // 后续采样周期。
        if (timerfd_settime(timer_fd_, 0, &timer_spec, nullptr) == -1) {
            throw std::runtime_error(std::string("timerfd_settime failed: ") + std::strerror(errno));
        }
        // 注册两个 fd 到 epoll
        add_to_epoll(epoll_fd_, timer_fd_);
        add_to_epoll(epoll_fd_, stop_fd_);
    } catch (...) {
        close_fds();
        throw;
    }
}

EventLoop::~EventLoop()
{
    close_fds();
}

// 正常退出和构造失败都走这里，只关闭已取得的句柄。
void EventLoop::close_fds() const noexcept
{
    if (stop_fd_ != -1) {
        close(stop_fd_);
    }
    if (timer_fd_ != -1) {
        close(timer_fd_);
    }
    if (epoll_fd_ != -1) {
        close(epoll_fd_);
    }
}

void EventLoop::run(const std::function<void()>& timer_callback)
{
    epoll_event events[2]{};

    while (true) {
        const int event_count = epoll_wait(epoll_fd_, events, 2, -1);//永久阻塞,直到事件唤醒
        if (event_count == -1) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(std::string("epoll_wait failed: ") + std::strerror(errno));
        }
        //处理每个事件
        for (int index = 0; index < event_count; ++index) {
            //退出事件，收到 SIGINT/SIGTERM后,返回
            if (events[index].data.fd == stop_fd_) {
                return;
            }

            // 定时器事件，读取 timerfd 并调用回调函数。
            std::uint64_t expirations = 0;
            if (read(timer_fd_, &expirations, sizeof(expirations)) != sizeof(expirations)) {
                if (errno == EAGAIN || errno == EINTR) {
                    continue;
                }
                throw std::runtime_error(std::string("timerfd read failed: ") + std::strerror(errno));
            }
            timer_callback();
        }
    }
}

int EventLoop::stop_event_fd() const
{
    return stop_fd_;
}
