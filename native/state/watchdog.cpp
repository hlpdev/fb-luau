#include "state/watchdog.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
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
#if defined(__x86_64__) || defined(_M_X64)
#include <intrin.h>
#define FBL_CYCLES 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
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

#ifdef _WIN32
// QueryPerformanceCounter's reading.
int64_t performance_counter() noexcept {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

int64_t performance_frequency() noexcept {
    static const int64_t frequency = [] {
        LARGE_INTEGER counts{};
        QueryPerformanceFrequency(&counts);
        return counts.QuadPart;
    }();
    return frequency;
}
#endif

#ifdef FBL_CYCLES
// Whether the processor's time stamp counter runs at one rate, whatever its cores' speeds and
// sleeps, so the cycles QueryThreadCycleTime counts in it are time.
bool invariant_tsc() noexcept {
    std::array<int, 4> registers{};
    constexpr unsigned int extended = 0x80000000U;
    constexpr unsigned int power_management = 0x80000007U;
    __cpuid(registers.data(), static_cast<int>(extended));
    if (std::bit_cast<unsigned int>(registers[0]) < power_management) {
        return false;
    }
    __cpuid(registers.data(), static_cast<int>(power_management));
    constexpr unsigned int invariant = 1U << 8U;
    return (std::bit_cast<unsigned int>(registers[3]) & invariant) != 0;
}

const bool counts_cycles = invariant_tsc();

// The time stamp counter's and QueryPerformanceCounter's readings as the library loads, which the
// counter's rate is measured from, more closely the longer the process runs.
struct tsc_origin_t {
    int64_t cycles = 0;
    int64_t counter = 0;
};

tsc_origin_t tsc_now() noexcept {
    return {
        .cycles = static_cast<int64_t>(__rdtsc()),
        .counter = performance_counter(),
    };
}

const tsc_origin_t tsc_origin = tsc_now();
#endif

// The watchdog: the watches, which its States own, and the deadline it waits for, or none. Its
// thread holds the mutex while it reads the watches; a State takes it to be watched, and, but on
// Windows, to wake it.
struct watchdog_t {
    std::mutex mutex;
    std::vector<std::weak_ptr<fbl::watch_t>> watches;
    std::atomic<int64_t> waiting_for{ fbl::watch_t::none };
    // How many times its thread has looked, for the tests.
    std::atomic<int64_t> wakes{ 0 };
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

// The longest the watchdog waits at once, an hour, so a deadline years away is a wait the system
// takes, not one it refuses.
constexpr int64_t longest_wait = int64_t{ 3600 } * 1000000000;

// Runs the watchdog's thread ahead of the program's, as far as the system lets it, so a busy
// processor, every core of it a program's work, doesn't keep it from marking a deadline: Windows'
// time-critical priority, and elsewhere the most of SCHED_FIFO, which Linux gives only a process
// that may have it, leaving the thread as it was.
void raise_priority() noexcept {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#else
    sched_param parameters{};
    parameters.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &parameters);
#endif
}

// The watchdog's thread: it marks what's past, then waits for the soonest deadline, or to be
// woken for a sooner one.
void watch_over(watchdog_t& dog) {
    raise_priority();
#ifdef _WIN32
    for (;;) {
        int64_t then = fbl::watch_t::none;
        {
            const std::scoped_lock lock(dog.mutex);
            then = looked(dog);
            dog.wakes.fetch_add(1, std::memory_order_relaxed);
        }
        if (then == fbl::watch_t::none) {
            WaitForSingleObject(dog.waiter.woken, INFINITE);
            continue;
        }
        // Relative, in 100 ns, at least one, and at most the longest wait.
        const int64_t now = fbl::watch_ticks(fbl::budget_now());
        LARGE_INTEGER due{};
        due.QuadPart = -std::clamp<int64_t>((then - now) / 100, 1, longest_wait / 100);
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
        dog.wakes.fetch_add(1, std::memory_order_relaxed);
        if (then == fbl::watch_t::none) {
            dog.woken.wait(lock);
        } else {
            const int64_t now = fbl::watch_ticks(fbl::budget_now());
            const int64_t until = then - now > longest_wait ? now + longest_wait : then;
            dog.woken.wait_until(
                lock, steady_t::time_point(std::chrono::duration_cast<steady_t::duration>(
                          std::chrono::nanoseconds(until))));
        }
    }
#endif
}

// Keeps the library loaded for the process's life, as the watchdog's thread runs in it until the
// process ends: unloading it would leave the thread in code that's gone.
void pin_library() noexcept {
#ifdef _WIN32
    HMODULE module = nullptr;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): an address in the library.
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&watch_over), &module);
#else
    Dl_info found{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): an address in the library.
    if (dladdr(reinterpret_cast<void*>(&watch_over), &found) != 0 && found.dli_fname != nullptr) {
        // A handle never closed, which RTLD_NODELETE makes the library's for good.
        dlopen(found.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    }
#endif
}

} // namespace

namespace fbl {

std::chrono::steady_clock::time_point budget_now() noexcept {
#ifdef _WIN32
    const int64_t frequency = performance_frequency();
    const int64_t counter = performance_counter();
    constexpr int64_t billion = 1000000000;
    int64_t nanoseconds = 0;
    if (frequency == 10000000) {
        nanoseconds = counter * 100;
    } else {
        nanoseconds =
            ((counter / frequency) * billion) + ((counter % frequency) * billion / frequency);
    }
    return std::chrono::steady_clock::time_point(
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::nanoseconds(nanoseconds)));
#else
    return std::chrono::steady_clock::now();
#endif
}

int64_t thread_cpu_ticks() noexcept {
#ifdef _WIN32
#ifdef FBL_CYCLES
    if (counts_cycles) {
        ULONG64 cycles = 0;
        QueryThreadCycleTime(GetCurrentThread(), &cycles);
        return static_cast<int64_t>(cycles);
    }
#endif
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME& time) {
        return static_cast<int64_t>((static_cast<uint64_t>(time.dwHighDateTime) << 32U) |
                                    time.dwLowDateTime);
    };
    return ticks(kernel) + ticks(user);
#else
    timespec now{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
    constexpr int64_t billion = 1000000000;
    return (static_cast<int64_t>(now.tv_sec) * billion) + now.tv_nsec;
#endif
}

int64_t thread_cpu_nanoseconds(int64_t ticks) noexcept {
#ifdef _WIN32
#ifdef FBL_CYCLES
    if (counts_cycles) {
        const int64_t counted = performance_counter() - tsc_origin.counter;
        const auto cycled = static_cast<int64_t>(__rdtsc()) - tsc_origin.cycles;
        if (counted <= 0 || cycled <= 0) {
            return ticks;
        }
        // Cycles a second: what the counter's run in the time QueryPerformanceCounter has.
        const double rate = static_cast<double>(cycled) *
                            static_cast<double>(performance_frequency()) /
                            static_cast<double>(counted);
        return static_cast<int64_t>(static_cast<double>(ticks) * 1e9 / rate);
    }
#endif
    constexpr int64_t hundreds = 100;
    return ticks * hundreds;
#else
    return ticks;
#endif
}

watchdog_stats_t watchdog_stats() noexcept {
    watchdog_t* const dog = made_watchdog.load();
    if (dog == nullptr) {
        return {};
    }
    try {
        const std::scoped_lock lock(dog->mutex);
        return {
            .watches = dog->watches.size(),
            .waiting_for = dog->waiting_for.load(),
            .wakes = dog->wakes.load(),
        };
    } catch (const std::exception&) {
        return {};
    }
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
    // Those whose States closed go as one's added, so a program that makes and closes States that
    // never run a call doesn't heap them up while the watchdog has nothing to wake for.
    std::erase_if(dog.watches, [](const std::weak_ptr<watch_t>& weak) { return weak.expired(); });
    dog.watches.emplace_back(watch);
    if (!dog.started) {
        pin_library();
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
