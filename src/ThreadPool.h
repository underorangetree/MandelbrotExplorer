#pragma once
#include <functional>
#if !defined(MANDELBROT_EXPLORER_SINGLE_THREAD)
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#endif

using Task = std::function<void()>;

#if defined(MANDELBROT_EXPLORER_SINGLE_THREAD)
// WebAssembly builds use one WASM instance per Web Worker and parallelize
// across tiles in JavaScript; a worker thread per instance would require
// pthreads/SharedArrayBuffer and cross-origin isolation. Run tasks inline.
class ThreadPool {
public:
    explicit ThreadPool(int max_tasks, int thread_count = 0) {
        (void)max_tasks;
        (void)thread_count;
    }
    ThreadPool(const ThreadPool&) = delete;
    auto operator=(const ThreadPool&) -> ThreadPool& = delete;
    ThreadPool(ThreadPool&&) = delete;
    auto operator=(ThreadPool&&) -> ThreadPool& = delete;
    ~ThreadPool() = default;
    void enqueue(Task task) {
        if (task) {
            task();
        }
    }
    void wait_all_idle() {}
    [[nodiscard]] auto thread_count() const -> int { return 1; }
};
#else
class ThreadPool {
private:
    std::vector<std::thread> workers;
    std::vector<Task> tasks;
    std::mutex mtx;
    std::condition_variable cv;
    bool stop = false;
    int pending_tasks = 0;
    std::condition_variable pending_cv;
public:
    // thread_count <= 0 selects std::thread::hardware_concurrency() workers.
    explicit ThreadPool(int max_tasks, int thread_count = 0);
    ThreadPool(const ThreadPool&) = delete;
    auto operator=(const ThreadPool&) -> ThreadPool& = delete;
    ThreadPool(ThreadPool&&) = delete;
    auto operator=(ThreadPool&&) -> ThreadPool& = delete;
    ~ThreadPool();
    void enqueue(Task task);
    void wait_all_idle();
    [[nodiscard]] auto thread_count() const -> int;
};
#endif
