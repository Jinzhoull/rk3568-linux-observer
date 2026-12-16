/*
 * 采样和发布都在事件循环线程，队列只负责按顺序缓冲一批指标。
 */
#pragma once

#include <cstddef>
#include <deque>
#include <utility>

template <typename T>
class BoundedQueue
{
public:
    explicit BoundedQueue(std::size_t capacity)
        : capacity_(capacity)
    {
    }

    // 满载时返回 false，保留已排队的指标。
    bool push(T item)
    {
        if (queue_.size() == capacity_) {
            return false;
        }

        queue_.push_back(std::move(item));
        return true;
    }

    // 尝试立刻取出最早入队的元素，移动到输出参数 item。队列为空时返回 false，item 保持原值。
    bool try_pop(T& item)
    {
        if (queue_.empty()) {
            return false;
        }

        item = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

private:
    // capacity_ 是最大元素数，queue_ 按先进先出保存尚未消费的元素。
    const std::size_t capacity_;
    std::deque<T> queue_;
};
