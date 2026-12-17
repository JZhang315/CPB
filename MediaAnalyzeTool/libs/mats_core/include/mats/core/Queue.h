#pragma once
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace mats {

// Bounded thread-safe queue with close semantics for producer/consumer pipelines.
template <typename T>
class ThreadSafeQueue {
 public:
  explicit ThreadSafeQueue(size_t maxSize = 0) : maxSize_(maxSize) {}

  // Returns false if the queue is closed. If full and dropOldest is set, drops the oldest item.
  bool push(T item, bool dropOldest = true) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (closed_) return false;
    if (maxSize_ && queue_.size() >= maxSize_) {
      if (dropOldest) {
        queue_.pop_front();
        ++dropped_;
      } else {
        notFull_.wait(lock, [&] { return closed_ || queue_.size() < maxSize_; });
        if (closed_) return false;
      }
    }
    queue_.push_back(std::move(item));
    notEmpty_.notify_one();
    return true;
  }

  // Blocks up to timeout; returns nullopt on timeout or when closed and empty.
  std::optional<T> pop(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!notEmpty_.wait_for(lock, timeout, [&] { return closed_ || !queue_.empty(); })) return std::nullopt;
    if (queue_.empty()) return std::nullopt;
    T item = std::move(queue_.front());
    queue_.pop_front();
    notFull_.notify_one();
    return item;
  }

  std::optional<T> tryPop() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.empty()) return std::nullopt;
    T item = std::move(queue_.front());
    queue_.pop_front();
    notFull_.notify_one();
    return item;
  }

  void close() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    notEmpty_.notify_all();
    notFull_.notify_all();
  }
  void reopen() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = false;
  }
  bool closed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
  }
  size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
  }
  size_t dropped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dropped_;
  }
  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    notFull_.notify_all();
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable notEmpty_, notFull_;
  std::deque<T> queue_;
  size_t maxSize_;
  size_t dropped_ = 0;
  bool closed_ = false;
};

}  // namespace mats
