#pragma once
#include <chrono>
#include <mutex>
#include <thread>
#include <algorithm>

namespace bandit {
class DownloadBudget {
    using Clock = std::chrono::steady_clock;
    std::mutex lock_;
    Clock::time_point next_{};
    unsigned long long rate_ = 0;
public:
    void Configure(int limit) {
        std::lock_guard<std::mutex> guard(lock_);
        auto rate = limit >= 1 && limit <= 7 ? 1048576ull << (limit - 1) : 0;
        if (rate != rate_) { rate_ = rate; next_ = Clock::now(); }
    }
    void Charge(unsigned bytes) {
        Clock::time_point deadline;
        {
            std::lock_guard<std::mutex> guard(lock_);
            if (!rate_ || !bytes) return;
            next_ = (std::max)(next_, Clock::now()) + std::chrono::nanoseconds(bytes * 1000000000ull / rate_);
            deadline = next_;
        }
        std::this_thread::sleep_until(deadline);
    }
};
inline DownloadBudget downloads;
}
