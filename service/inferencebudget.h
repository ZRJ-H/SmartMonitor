#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>

// One heavy inference/warmup across all sessions. FIFO within each class;
// when both are waiting, at most three realtime turns before an offline turn.
class InferenceBudget {
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<uint64_t> realtime_, offline_;
    uint64_t sequence_ = 0;
    int burst_ = 0;
    bool active_ = false;

  public:
    static InferenceBudget &instance() {
        static InferenceBudget budget;
        return budget;
    }
    class Turn {
        InferenceBudget &budget_;

      public:
        explicit Turn(bool offline = false, InferenceBudget &budget = instance()) : budget_(budget) {
            auto &b = budget_;
            std::unique_lock<std::mutex> lock(b.mutex_);
            const auto id = ++b.sequence_;
            auto &queue = offline ? b.offline_ : b.realtime_;
            queue.push_back(id);
            b.ready_.wait(lock, [&] {
                const bool chooseOffline = !b.offline_.empty() && (b.realtime_.empty() || b.burst_ >= 3);
                return !b.active_ && chooseOffline == offline && queue.front() == id;
            });
            queue.pop_front();
            b.active_ = true;
            b.burst_ = offline ? 0 : b.burst_ + 1;
        }
        ~Turn() {
            auto &b = budget_;
            {
                std::lock_guard<std::mutex> lock(b.mutex_);
                b.active_ = false;
            }
            b.ready_.notify_all();
        }
        Turn(const Turn &) = delete;
        Turn &operator=(const Turn &) = delete;
    };
};
