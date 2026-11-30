/*
 * 创建 epoll、1 秒周期 timerfd 和退出 eventfd，把可读事件分发给对应处理逻辑。
 * run 在当前线程执行回调；request_stop 和信号处理路径通过 eventfd 唤醒 epoll_wait。
 */
#include "agent/event_loop.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace
{
// 内部 token 与外部 fd token 分开，避免回调表查找系统 timer/stop 事件。
constexpr std::uint64_t timer_event_token = 1;
constexpr std::uint64_t stop_event_token = 2;

// 统一设置 EPOLLIN 监听并写入自定义 token。
void add_to_epoll(int epoll_fd, int watched_fd, std::uint64_t token)
{
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.u64 = token;

    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, watched_fd, &event) == -1) {
        throw std::runtime_error(std::string("epoll_ctl failed: ") + std::strerror(errno));
    }
}

void drain_eventfd(int fd)
{
    // eventfd 为非阻塞模式；读空即可清除本轮退出通知。
    std::uint64_t value = 0;
    while (read(fd, &value, sizeof(value)) == sizeof(value)) {
    }
}
} // namespace

EventLoop::EventLoop()
{
    // 构造期间任一步失败都关闭已经创建的 fd，避免资源泄漏。
    epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd_ == -1) {
        throw std::runtime_error(std::string("epoll_create1 failed: ") + std::strerror(errno));
    }

    timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (timer_fd_ == -1) {
        close(epoll_fd_);
        throw std::runtime_error(std::string("timerfd_create failed: ") + std::strerror(errno));
    }

    stop_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (stop_fd_ == -1) {
        close(timer_fd_);
        close(epoll_fd_);
        throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
    }

    itimerspec timer_spec{};
    timer_spec.it_value.tv_sec = 1;
    timer_spec.it_interval.tv_sec = 1;
    if (timerfd_settime(timer_fd_, 0, &timer_spec, nullptr) == -1) {
        close(stop_fd_);
        close(timer_fd_);
        close(epoll_fd_);
        throw std::runtime_error(std::string("timerfd_settime failed: ") + std::strerror(errno));
    }

    try {
        add_to_epoll(epoll_fd_, timer_fd_, timer_event_token);
        add_to_epoll(epoll_fd_, stop_fd_, stop_event_token);
    } catch (...) {
        close(stop_fd_);
        close(timer_fd_);
        close(epoll_fd_);
        throw;
    }
}

EventLoop::~EventLoop()
{
    // 关闭顺序从外部 stop/timer 到 epoll，所有 fd 均支持重复安全判断。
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

void EventLoop::add_readable_fd(int fd, std::function<void()> callback)
{
    if (fd < 0 || !callback) {
        throw std::invalid_argument("Invalid EventLoop readable source");
    }

    const std::uint64_t token = next_external_token_++;
    add_to_epoll(epoll_fd_, fd, token);
    external_callbacks_.emplace(token, std::move(callback));
}

void EventLoop::run(const std::function<void()>& timer_callback)
{
    // epoll_wait 永久阻塞，直到 timerfd、eventfd 或外部可读 fd 就绪。
    epoll_event events[16]{};

    while (true) {
        const int event_count = epoll_wait(epoll_fd_, events, 16, -1);
        if (event_count == -1) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(std::string("epoll_wait failed: ") + std::strerror(errno));
        }

        for (int index = 0; index < event_count; ++index) {
            if (events[index].data.u64 == stop_event_token) {
                drain_eventfd(stop_fd_);
                return;
            }

            if (events[index].data.u64 == timer_event_token) {
                std::uint64_t expirations = 0;
                if (read(timer_fd_, &expirations, sizeof(expirations)) != sizeof(expirations)) {
                    if (errno != EAGAIN) {
                        throw std::runtime_error(
                            std::string("timerfd read failed: ") + std::strerror(errno));
                    }
                    continue;
                }

                // 一次读取会消费累计到期次数；这里仅执行一次回调，不循环补采 expirations 次。
                timer_callback();
                continue;
            }

            const auto callback = external_callbacks_.find(events[index].data.u64);
            if (callback != external_callbacks_.end()) {
                callback->second();
            }
        }
    }
}

void EventLoop::request_stop() const
{
    const std::uint64_t value = 1;
    const ssize_t result = write(stop_fd_, &value, sizeof(value));
    if (result == -1 && errno != EAGAIN) {
        throw std::runtime_error(std::string("eventfd write failed: ") + std::strerror(errno));
    }
}

int EventLoop::stop_event_fd() const
{
    return stop_fd_;
}
