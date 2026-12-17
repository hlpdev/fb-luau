#pragma once

// The time budget's watchdog: one thread of the process's, which wakes as the soonest deadline of
// a State's running call passes and marks that State's watch, so Luau's safe points look at a
// flag and not the clock, which costs a script some 20 ns at each turn of a loop and each call.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>

namespace fbl {

// What a State with a time budget and the watchdog share: the deadline of the call the State
// runs, in nanoseconds of the steady clock, or none outside one; and the last deadline the
// watchdog found past. A safe point raises the timeout once the two are the same, as the clock
// then says.
struct watch_t {
    static constexpr int64_t none = INT64_MAX;
    std::atomic<int64_t> deadline{ none };
    std::atomic<int64_t> expired{ INT64_MIN };
};

// The steady clock's now, as the time budget reads it: on Windows, QueryPerformanceCounter's, with
// no division at its usual 10 MHz, as steady_clock's through winpthreads takes 22 ns on a PC where
// this takes 15; elsewhere steady_clock's.
std::chrono::steady_clock::time_point budget_now() noexcept;

// The calling thread's processor time so far, user and kernel, as a CPU time budget counts it, in
// the clock's own ticks: on Windows, the processor's cycles, by QueryThreadCycleTime, where its
// time stamp counter is invariant, as on every x64 processor of the last 15 years, or else
// GetThreadTimes' 100 ns, which the system counts at its timer's ticks, 15.6 ms by default;
// elsewhere, CLOCK_THREAD_CPUTIME_ID's nanoseconds.
int64_t thread_cpu_ticks() noexcept;

// `ticks` of thread_cpu_ticks, the difference of two readings, in nanoseconds: Windows' cycles at
// the rate the time stamp counter has run against QueryPerformanceCounter since the library
// loaded.
int64_t thread_cpu_nanoseconds(int64_t ticks) noexcept;

// A deadline's nanoseconds of the steady clock, as a watch keeps it; the clock's last time point
// is none, a deadline that never comes.
int64_t watch_ticks(std::chrono::steady_clock::time_point deadline) noexcept;

// What the watchdog has, for the tests: the watches it holds, the deadline it waits for, and how
// many times it's looked; all 0 before it's made.
struct watchdog_stats_t {
    size_t watches = 0;
    int64_t waiting_for = 0;
    int64_t wakes = 0;
};
watchdog_stats_t watchdog_stats() noexcept;

// A new watch, which the watchdog watches until it's let go, starting the watchdog's thread the
// first time, which runs ahead of the program's, as far as the system lets it, and pins the
// library, so it's never unloaded from under the thread. It throws std::bad_alloc, or
// std::system_error.
std::shared_ptr<watch_t> new_watch();

// Says the State's call runs until `deadline`, a watch_ticks, waking the watchdog when it's
// sooner than the deadline it waits for.
void arm_watch(watch_t& watch, int64_t deadline) noexcept;

// Says the State runs no call.
void disarm_watch(watch_t& watch) noexcept;

} // namespace fbl
