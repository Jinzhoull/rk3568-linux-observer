/*
 * 带互斥锁的固定容量 FIFO；push 非阻塞，满载时拒绝本次新消息。
 * try_pop 立即返回，wait_and_pop 等待；shutdown 禁止入队并唤醒等待者。
 */
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <utility>

// push 的结果用于区分成功、容量丢弃和 shutdown 后拒绝。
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
    // capacity 是硬上限；容量为零通常意味着调用方配置错误。
    explicit BoundedQueue(std::size_t capacity)
        : capacity_(capacity)
    {
        if (capacity_ == 0) {
            throw std::invalid_argument("BoundedQueue capacity must be greater than zero");
        }
    }

    // 非阻塞生产策略：队列满时丢弃最新 item，保证 EventLoop 不被消费者拖住。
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

    // 阻塞读取；shutdown 后且队列已排空时返回 false，供消费者安全退出。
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

    // 队列关闭后禁止新数据，并唤醒所有等待的消费者。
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
