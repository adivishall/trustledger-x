#pragma once
// ===========================================================================
// TrustLedger X — core/Concurrency.h
//
// BlockingQueue<T> and ThreadPool: the multithreading building blocks.
//
// Used for real work:
//   * IntegrityEngine verifies a large hash chain by splitting it into
//     segments hashed in parallel on the pool (CPU-bound SHA-256 work).
//   * EvidenceService verifies a batch of evidence packages in parallel.
//   * The Scheduler runs a background thread (std::thread + condition
//     variable) that executes due scheduled transactions.
//
// Primitives demonstrated: std::thread, std::mutex, std::lock_guard,
// std::unique_lock, std::condition_variable, std::atomic, std::future /
// std::packaged_task, move-only task objects.
//
// Safety rules (documented for the viva):
//   * The SQLite connection is NEVER touched from pool threads. Workers only
//     receive immutable copies of data (hash inputs) and return results.
//   * close() wakes every waiter; the destructor joins all threads (RAII), so
//     no thread can outlive the objects it references.
// ===========================================================================

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace tlx {

template <typename T>
class BlockingQueue {
public:
    explicit BlockingQueue(std::size_t capacity = 0) : m_capacity(capacity) {}
    BlockingQueue(const BlockingQueue&) = delete;
    BlockingQueue& operator=(const BlockingQueue&) = delete;

    // Returns false when the queue has been closed.
    bool push(T item) {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_notFull.wait(lock, [&] { return m_closed || m_capacity == 0 || m_items.size() < m_capacity; });
        if (m_closed) return false;
        m_items.push(std::move(item));
        lock.unlock();
        m_notEmpty.notify_one();
        return true;
    }

    // Blocks until an item is available or the queue is closed and drained.
    std::optional<T> pop() {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_notEmpty.wait(lock, [&] { return m_closed || !m_items.empty(); });
        if (m_items.empty()) return std::nullopt;
        T item = std::move(m_items.front());
        m_items.pop();
        lock.unlock();
        m_notFull.notify_one();
        return item;
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_closed = true;
        }
        m_notEmpty.notify_all();
        m_notFull.notify_all();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_items.size();
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_notEmpty;
    std::condition_variable m_notFull;
    std::queue<T> m_items;
    std::size_t m_capacity;
    bool m_closed{false};
};

class ThreadPool {
public:
    explicit ThreadPool(std::size_t threads = std::thread::hardware_concurrency()) {
        if (threads == 0) threads = 2;
        m_workers.reserve(threads);
        for (std::size_t i = 0; i < threads; ++i) {
            m_workers.emplace_back([this] { workerLoop(); });
        }
    }
    ~ThreadPool() {
        m_tasks.close();
        for (std::thread& t : m_workers) {
            if (t.joinable()) t.join();
        }
    }
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    std::size_t size() const noexcept { return m_workers.size(); }
    std::size_t completedTasks() const noexcept { return m_completed.load(); }

    // Function template: accepts any callable, returns a typed future.
    template <typename F>
    auto submit(F&& fn) -> std::future<std::invoke_result_t<std::decay_t<F>>> {
        using R = std::invoke_result_t<std::decay_t<F>>;
        auto task = std::make_shared<std::packaged_task<R()>>(std::forward<F>(fn));
        std::future<R> fut = task->get_future();
        if (!m_tasks.push([task] { (*task)(); })) {
            throw std::runtime_error("ThreadPool is shutting down");
        }
        return fut;
    }

private:
    void workerLoop() {
        while (auto task = m_tasks.pop()) {
            (*task)();      // packaged_task captures exceptions into the future
            m_completed.fetch_add(1, std::memory_order_relaxed);
        }
    }

    BlockingQueue<std::function<void()>> m_tasks;
    std::vector<std::thread> m_workers;
    std::atomic<std::size_t> m_completed{0};
};

} // namespace tlx
