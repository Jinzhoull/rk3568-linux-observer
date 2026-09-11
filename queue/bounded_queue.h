#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <utility>

enum class PushResult
{
    Pushed,
    DroppedFull,
    Shutdown,
};

template <typename T>
class BoundedQueue
{
public:
    explicit BoundedQueue(std::size_t capacity)
        : capacity_(capacity)
    {
        if (capacity_ == 0) {
            throw std::invalid_argument("BoundedQueue capacity must be greater than zero");
        }
    }

    // Non-blocking producer policy: when full, discard the newest item.
    PushResult push(T item)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shutdown_) {
            return PushResult::Shutdown;
        }
        if (queue_.size() == capacity_) {
            return PushResult::DroppedFull;
        }

        queue_.push_back(std::move(item));
        not_empty_.notify_one();
        return PushResult::Pushed;
    }

    bool try_pop(T& item)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }

        item = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

    // Returns false when shutdown has completed and no queued item remains.
    bool wait_and_pop(T& item)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait(lock, [this] { return shutdown_ || !queue_.empty(); });
        if (queue_.empty()) {
            return false;
        }

        item = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

    void shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            shutdown_ = true;
        }
        not_empty_.notify_all();
    }

private:
    const std::size_t capacity_;
    std::deque<T> queue_;
    std::mutex mutex_;
    std::condition_variable not_empty_;
    bool shutdown_{false};
};
