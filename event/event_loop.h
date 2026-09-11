#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>

class EventLoop
{
public:
    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void add_readable_fd(int fd, std::function<void()> callback);
    void run(const std::function<void()>& timer_callback);
    void request_stop() const;
    int stop_event_fd() const;

private:
    int epoll_fd_{-1};
    int timer_fd_{-1};
    int stop_fd_{-1};
    std::uint64_t next_external_token_{3};
    std::unordered_map<std::uint64_t, std::function<void()>> external_callbacks_;
};
