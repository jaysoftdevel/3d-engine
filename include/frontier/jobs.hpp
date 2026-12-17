#pragma once
#include <algorithm>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#if defined(__linux__)
#include <sched.h>
#endif
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace rf {
inline unsigned availableHardwareThreads() {
    unsigned count = std::max(1u, std::thread::hardware_concurrency());
#if defined(__linux__)
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0)
        count = std::min(count, unsigned(std::max(1, CPU_COUNT(&allowed))));
#endif
    return count;
}

class Jobs {
    inline static thread_local const Jobs *activePool = nullptr;
    struct WorkItem {
        std::function<void()> callable;
        void *batch = nullptr;
        void (*runLane)(void *, size_t) = nullptr;
        size_t lane = 0;
        void run() { if (runLane) runLane(batch, lane); else callable(); }
    };

    std::mutex mutex;
    std::condition_variable ready;
    bool stopping = false;
    std::queue<WorkItem> work;
    std::vector<std::thread> workers;

    void stopWorkers() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_all();
        for (auto &worker : workers) worker.join();
    }

  public:
    explicit Jobs(unsigned count = 0) {
        if (!count) {
            const unsigned available = std::max(1u, availableHardwareThreads() - 1);
            count = available;
#ifdef _MSC_VER
            char *value = nullptr;
            const auto error = _dupenv_s(&value, nullptr, "JSD_WORKERS");
            const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
            const char *setting = error == 0 ? owned.get() : nullptr;
#else
            const char *setting = std::getenv("JSD_WORKERS");
#endif
            if (setting) {
                char *end = nullptr;
                unsigned long requested = std::strtoul(setting, &end, 10);
                if (end == setting || *end || requested == 0 || requested > 256)
                    throw std::invalid_argument("JSD_WORKERS must be an integer from 1 to 256");
                count = unsigned(std::min<unsigned long>(requested, available));
            }
        }
        workers.reserve(count);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers.emplace_back([this] {
                    activePool = this;
                    for (;;) {
                        WorkItem item;
                        {
                            std::unique_lock lock(mutex);
                            ready.wait(lock, [this] { return stopping || !work.empty(); });
                            if (stopping && work.empty()) return;
                            item = std::move(work.front());
                            work.pop();
                        }
                        item.run();
                    }
                });
        } catch (...) {
            stopWorkers();
            throw;
        }
    }
    ~Jobs() { stopWorkers(); }
    template <class F> auto submit(F f) {
        using R = decltype(f());
        auto p = std::make_shared<std::packaged_task<R()>>(std::move(f));
        auto future = p->get_future();
        {
            std::lock_guard lock(mutex);
            work.push({[p] { (*p)(); }});
        }
        ready.notify_one();
        return future;
    }
    // Small jobs and nested work stay local; GL remains on the owning render thread.
    template <class F> unsigned parallelFor(size_t size, size_t grain, F &&fn) {
        grain = std::max<size_t>(1, grain);
        unsigned lanes = unsigned(std::min<size_t>({workers.size() + 1, availableHardwareThreads(),
                                                    size / grain + (size % grain != 0)}));
        if (lanes < 2 || activePool == this) { fn(0, size); return 1; }

        // A group of range jobs shares one completion state. Queue entries
        // contain a pointer and a lane, without per-lane futures or heap closures.
        struct Batch {
            F &fn;
            size_t quotient, remainder;
            std::mutex lock;
            std::condition_variable done;
            unsigned pending = 0;
            size_t firstFailure = size_t(-1);
            std::exception_ptr failure;

            Batch(F &operation, size_t total, unsigned count)
                : fn(operation), quotient(total / count), remainder(total % count) {}

            void invoke(size_t lane) {
                const size_t lo = lane * quotient + std::min(lane, remainder);
                const size_t count = quotient + (lane < remainder);
                std::exception_ptr error;
                try { fn(lo, lo + count); }
                catch (...) { error = std::current_exception(); }
                std::lock_guard guard(lock);
                if (error && lane < firstFailure) {
                    failure = error;
                    firstFailure = lane;
                }
                if (lane && --pending == 0) done.notify_one();
            }
        } batch(fn, size, lanes);

        std::exception_ptr schedulingError;
        {
            std::lock_guard guard(mutex);
            try {
                for (unsigned lane = 1; lane < lanes; ++lane) {
                    work.push({{}, &batch, [](void *context, size_t index) {
                        static_cast<Batch *>(context)->invoke(index);
                    }, lane});
                    ++batch.pending;
                }
            } catch (...) { schedulingError = std::current_exception(); }
        }
        ready.notify_all();
        if (!schedulingError) {
            const auto prior = activePool;
            activePool = this;
            batch.invoke(0);
            activePool = prior;
        }
        std::unique_lock wait(batch.lock);
        batch.done.wait(wait, [&batch] { return batch.pending == 0; });
        if (schedulingError) std::rethrow_exception(schedulingError);
        if (batch.failure) std::rethrow_exception(batch.failure);
        return lanes;
    }
    unsigned count() const { return static_cast<unsigned>(workers.size()); }
};
} // namespace rf
