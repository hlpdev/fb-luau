#include "state/watchdog.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using steady_t = std::chrono::steady_clock;

#ifdef _WIN32
// Windows' timed waits, a condition variable's too, end at the system timer's ticks, 15.6 ms
// unless the process asks for finer, which would be every program's: the watchdog waits on a
// high-resolution waitable timer instead, where Windows has one (10 1803 on), and on an event a
// State sets to wake it, which stays set until it waits.
struct waiter_t {
    HANDLE timer = nullptr;
    HANDLE woken = nullptr;

    waiter_t() {
        timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                       TIMER_ALL_ACCESS);
        if (timer == nullptr) {
            timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        }
        woken = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (timer == nullptr || woken == nullptr) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "the time budget's watchdog");
        }
    }
};
#endif

// The watchdog: the watches, which its States own, and the deadline it waits for, or none. Its
// thread holds the mutex while it reads the watches; a State takes it to be watched, and, but on
// Windows, to wake it.
struct watchdog_t {
    std::mutex mutex;
    std::vector<std::weak_ptr<fbl::watch_t>> watches;
    std::atomic<int64_t> waiting_for{ fbl::watch_t::none };
    bool started = false;
#ifdef _WIN32
    waiter_t waiter;
#else
    std::condition_variable woken;
#endif
};

// The process's watchdog, made once and never destroyed: its thread waits on it while the process
// ends, past static destructors. Once a watch is made, it's here, for arming one.
std::atomic<watchdog_t*> made_watchdog{ nullptr };

watchdog_t& the_watchdog() {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): kept for the process's life, on purpose.
    static auto* const made = new watchdog_t();
    made_watchdog.store(made);
    return *made;
}

// Marks each armed watch whose deadline is at or before `now` expired, letting go of those whose
// States are gone: the soonest deadline after `now`, or none.
int64_t marked(watchdog_t& dog, int64_t now) {
    int64_t soonest = fbl::watch_t::none;
    std::erase_if(dog.watches, [&](const std::weak_ptr<fbl::watch_t>& weak) {
        const std::shared_ptr<fbl::watch_t> watch = weak.lock();
        if (watch == nullptr) {
            return true;
        }
        const int64_t deadline = watch->deadline.load();
        if (deadline == fbl::watch_t::none) {
            return false;
        }
        if (deadline <= now) {
            watch->expired.store(deadline, std::memory_order_relaxed);
        } else {
            soonest = std::min(soonest, deadline);
        }
        return false;
    });
    return soonest;
}

// Marks what's past, and says what it waits for next: the soonest deadline, or none. A State arms
// its watch and then reads what the watchdog waits for, and the watchdog says what it waits for
// and then reads the watches again, each in one order of every thread's, so one of them sees the
// other's: a deadline is never missed.
int64_t looked(watchdog_t& dog) {
    const int64_t now = fbl::watch_ticks(fbl::budget_now());
    const int64_t soonest = marked(dog, now);
    dog.waiting_for.store(soonest);
    const int64_t then = std::min(soonest, marked(dog, now));
    dog.waiting_for.store(then);
    return then;
}

// The watchdog's thread: it marks what's past, then waits for the soonest deadline, or to be
// woken for a sooner one.
void watch_over(watchdog_t& dog) {
#ifdef _WIN32
    for (;;) {
        int64_t then = fbl::watch_t::none;
        {
            const std::scoped_lock lock(dog.mutex);
            then = looked(dog);
        }
        if (then == fbl::watch_t::none) {
            WaitForSingleObject(dog.waiter.woken, INFINITE);
            continue;
        }
        // Relative, in 100 ns, at least one.
        const int64_t now = fbl::watch_ticks(fbl::budget_now());
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<int64_t>((then - now) / 100, 1);
        if (SetWaitableTimer(dog.waiter.timer, &due, 0, nullptr, nullptr, FALSE) == 0) {
            Sleep(1);
            continue;
        }
        const std::array<HANDLE, 2> handles = { dog.waiter.woken, dog.waiter.timer };
        WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
    }
#else
    std::unique_lock lock(dog.mutex);
    for (;;) {
        const int64_t then = looked(dog);
        if (then == fbl::watch_t::none) {
            dog.woken.wait(lock);
        } else {
            dog.woken.wait_until(
                lock, steady_t::time_point(std::chrono::duration_cast<steady_t::duration>(
                          std::chrono::nanoseconds(then))));
        }
    }
#endif
}

} // namespace

namespace fbl {

std::chrono::steady_clock::time_point budget_now() noexcept {
#ifdef _WIN32
    static const int64_t frequency = [] {
        LARGE_INTEGER counts{};
        QueryPerformanceFrequency(&counts);
        return counts.QuadPart;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    constexpr int64_t billion = 1000000000;
    int64_t nanoseconds = 0;
    if (frequency == 10000000) {
        nanoseconds = counter.QuadPart * 100;
    } else {
        nanoseconds = ((counter.QuadPart / frequency) * billion) +
                      ((counter.QuadPart % frequency) * billion / frequency);
    }
    return std::chrono::steady_clock::time_point(
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::nanoseconds(nanoseconds)));
#else
    return std::chrono::steady_clock::now();
#endif
}

int64_t watch_ticks(std::chrono::steady_clock::time_point deadline) noexcept {
    if (deadline == std::chrono::steady_clock::time_point::max()) {
        return watch_t::none;
    }
    const auto ticks =
        std::chrono::duration_cast<std::chrono::nanoseconds>(deadline.time_since_epoch()).count();
    return std::min<int64_t>(ticks, watch_t::none - 1);
}

std::shared_ptr<watch_t> new_watch() {
    watchdog_t& dog = the_watchdog();
    auto watch = std::make_shared<watch_t>();
    const std::scoped_lock lock(dog.mutex);
    dog.watches.emplace_back(watch);
    if (!dog.started) {
        std::thread(watch_over, std::ref(dog)).detach();
        dog.started = true;
    }
    return watch;
}

void arm_watch(watch_t& watch, int64_t deadline) noexcept {
    watch.deadline.store(deadline);
    // A watch is made only with the watchdog. Elsewhere than Windows, waking it locks its mutex.
    // NOLINTNEXTLINE(misc-const-correctness)
    watchdog_t* const dog = made_watchdog.load();
    if (dog == nullptr || deadline >= dog->waiting_for.load()) {
        return;
    }
    // Sooner than it waits for: it's woken, and reads the watches again.
#ifdef _WIN32
    SetEvent(dog->waiter.woken);
#else
    try {
        const std::scoped_lock lock(dog->mutex);
        dog->woken.notify_one();
    } catch (const std::exception&) {
        // A mutex that can't be locked is the platform's failure; the watchdog wakes at the
        // deadline it waits for, and then sees this one.
        return;
    }
#endif
}

void disarm_watch(watch_t& watch) noexcept {
    watch.deadline.store(watch_t::none, std::memory_order_relaxed);
}

} // namespace fbl
