#include "fbl.h"
#include "state/state.hpp"
#include "support.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

// Waits, up to 5 seconds, until `done` says it's so: whether it was.
template <typename Done>
bool waited_for(Done done) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// What the probe function saw of its State's watch, as a call ran it: whether the watchdog's mark
// was the running call's deadline.
bool probe_marked = false;
int probes = 0;

int32_t probe_callback(uint64_t state, int32_t frame, int64_t /*function*/, int32_t /*count*/) {
    const fbl::state_t* found = fbl::find_state(state);
    if (found != nullptr && found->watch != nullptr) {
        probe_marked = found->watch->expired.load() == found->armed;
        probes++;
    }
    fbl_frame_truncate(state, frame, 0);
    return FBL_OK;
}

// The nap function: sleeps 100 ms, using no processor time.
int32_t nap_callback(uint64_t state, int32_t frame, int64_t /*function*/, int32_t /*count*/) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    fbl_frame_truncate(state, frame, 0);
    return FBL_OK;
}

// Gives the State the global `nap`, which nap_callback runs.
void give_nap(const test_state_t& lua) {
    REQUIRE(fbl_callback_set(nap_callback));
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 1, "nap") == FBL_OK);
    REQUIRE(fbl_frame_set_global(lua.handle, frame, bytes_of("nap"), 3, 0) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

// The calling thread's processor time from `start`, a thread_cpu_ticks, to now.
std::chrono::nanoseconds cpu_since(int64_t start) {
    return std::chrono::nanoseconds(fbl::thread_cpu_nanoseconds(fbl::thread_cpu_ticks() - start));
}

// Keeps the processor busy until the thread's had `time` of it, or 5 seconds of the clock's pass.
void spin(std::chrono::milliseconds time) {
    const int64_t started = fbl::thread_cpu_ticks();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (cpu_since(started) < time && std::chrono::steady_clock::now() < until) {}
}

// Gives the State the global `probe`, which probe_callback runs.
void give_probe(const test_state_t& lua) {
    REQUIRE(fbl_callback_set(probe_callback));
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 1, "probe") == FBL_OK);
    REQUIRE(fbl_frame_set_global(lua.handle, frame, bytes_of("probe"), 5, 0) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

// Runs `source` in a new environment of the State's: the status.
int32_t run_in_environment(const test_state_t& lua, std::string_view source) {
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_sandbox_environment(lua.handle, frame) == FBL_OK);
    int32_t status = fbl_load_source_in(lua.handle, frame, bytes_of(source),
                                        static_cast<int64_t>(source.size()), "=script", 0);
    if (status == FBL_OK) {
        status = fbl_call_function(lua.handle, frame, 1, 0);
    }
    REQUIRE(fbl_frame_close(lua.handle, frame));
    return status;
}

} // namespace

TEST_CASE("freezing makes the globals and libraries read-only, once") {
    const test_state_t lua;
    CHECK(fbl_sandbox_is_frozen(lua.handle) == 0);
    REQUIRE(fbl_sandbox_freeze(lua.handle) == FBL_OK);
    REQUIRE(fbl_sandbox_freeze(lua.handle) == FBL_OK);
    CHECK(fbl_sandbox_is_frozen(lua.handle) == 1);
    CHECK(lua.run("x = 1") == FBL_RUNTIME);
    CHECK(lua.run("string.upper = nil") == FBL_RUNTIME);
    CHECK(lua.run("assert(string.upper('a') == 'A')") == FBL_OK);
}

TEST_CASE("an environment is a script's own, over the frozen globals") {
    const test_state_t lua;
    REQUIRE(lua.run("shared = 5") == FBL_OK);
    CHECK(run_in_environment(lua, "mine = 1 assert(shared == 5) assert(_G.mine == 1)") == FBL_OK);
    CHECK(fbl_sandbox_is_frozen(lua.handle) == 1);
    CHECK(run_in_environment(lua, "assert(mine == nil)") == FBL_OK);
    CHECK(run_in_environment(lua, "shared = 6 assert(shared == 6)") == FBL_OK);
    CHECK(run_in_environment(lua, "assert(shared == 5)") == FBL_OK);
    CHECK(run_in_environment(lua, "setmetatable(_G, nil)") == FBL_RUNTIME);
    CHECK(run_in_environment(lua, "math.pi = 1") == FBL_RUNTIME);
}

TEST_CASE("a call past its time budget is a timeout, which a pcall can't keep") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    const test_state_t lua(options);
    const auto started = std::chrono::steady_clock::now();
    CHECK(lua.run("while true do pcall(function() while true do end end) end") == FBL_TIMEOUT);
    CHECK(lua.error_message().contains("time budget of 20000 microseconds"));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
    CHECK(fbl_state_error_kind(lua.handle) == FBL_TIMEOUT);
    // The next call has its own.
    CHECK(lua.run("local n = 0 for i = 1, 1000 do n += i end") == FBL_OK);
}

TEST_CASE("the libraries, collectgarbage, loadstring, and environments are the options'") {
    fbl_state_options_t options = default_options();
    options.libraries = static_cast<int32_t>(static_cast<uint32_t>(FBL_LIBRARY_BASE) |
                                             static_cast<uint32_t>(FBL_LIBRARY_STRING));
    options.collect_garbage = FBL_COLLECT_NONE;
    const test_state_t narrow(options);
    CHECK(narrow.run("assert(math == nil and os == nil and collectgarbage == nil)") == FBL_OK);
    CHECK(narrow.run("assert(getfenv == nil and loadstring == nil)") == FBL_OK);
    options = default_options();
    options.collect_garbage = FBL_COLLECT_FULL;
    options.load_string = true;
    options.environments = true;
    const test_state_t wide(options);
    CHECK(wide.run("collectgarbage() assert(loadstring('return 1')() == 1) assert(getfenv)") ==
          FBL_OK);
}

TEST_CASE("a State's options out of range are refused") {
    int32_t status = FBL_OK;
    fbl_state_options_t options = default_options();
    options.time_budget = -1;
    CHECK(fbl_state_new(&options, &status) == 0);
    CHECK(status == FBL_MISUSE);
    options = default_options();
    options.libraries = 0x1000;
    CHECK(fbl_state_new(&options, &status) == 0);
    options = default_options();
    options.collect_garbage = 3;
    CHECK(fbl_state_new(&options, &status) == 0);
    CHECK(status == FBL_MISUSE);
}

TEST_CASE("a load into what isn't a table is refused") {
    const test_state_t lua;
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    CHECK(fbl_load_source_in(lua.handle, frame, bytes_of("x"), 1, "=x", 0) == FBL_MISUSE);
    CHECK(fbl_load_source_in(lua.handle, frame, bytes_of("x"), 1, "=x", -1) == FBL_MISUSE);
    CHECK(fbl_load_source_in(lua.handle, frame, bytes_of("x"), 1, "=x", 5) == FBL_MISUSE);
    CHECK(fbl_frame_count(lua.handle, frame) == 1);
    CHECK(fbl_frame_close(lua.handle, frame));
}

namespace {

// A script, run inside the shim's protected work by a table's __index, that finds the shim's own
// C function on the stack, and calls it with nothing, a number, a table, and a proxy: each call an
// error, as it trusts no caller. It counts the calls that failed in `refused`.
constexpr std::string_view probe = "refused = 0\n"
                                   "probe = setmetatable({}, { __index = function()\n"
                                   "  for level = 1, 50 do\n"
                                   "    local f, n = debug.info(level, 'fn')\n"
                                   "    if f == nil then break end\n"
                                   "    if n == 'fbl' then\n"
                                   "      for _, arg in { false, 1, {}, newproxy() } do\n"
                                   "        if arg == false then arg = nil end\n"
                                   "        if not pcall(f, arg) then refused += 1 end\n"
                                   "      end\n"
                                   "    end\n"
                                   "  end\n"
                                   "  return 7\n"
                                   "end })";

} // namespace

TEST_CASE("the shim's own function, reached by a script, runs nothing") {
    const test_state_t lua;
    REQUIRE(lua.run(probe) == FBL_OK);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_get_global(lua.handle, frame, bytes_of("probe"), 5) == FBL_OK);
    REQUIRE(fbl_frame_push_string(lua.handle, frame, bytes_of("x"), 1) == FBL_OK);
    REQUIRE(fbl_table_get(lua.handle, frame, 0, 1) == FBL_OK);
    double got = 0;
    CHECK(fbl_frame_number(lua.handle, frame, 2, &got));
    CHECK(got == 7);
    CHECK(fbl_frame_close(lua.handle, frame));
    // It was found and called four times, each refused, and the State goes on.
    CHECK(lua.run("assert(refused == 4, refused)") == FBL_OK);
}

TEST_CASE("getfenv and setfenv reach no thread's globals and no C function's environment") {
    fbl_state_options_t options = default_options();
    options.environments = true;
    options.load_string = true;
    const test_state_t lua(options);
    CHECK(lua.run("setfenv(0, {})") == FBL_RUNTIME);
    CHECK(lua.error_message().contains("a thread's globals can't be reached"));
    CHECK(lua.run("getfenv(0)") == FBL_RUNTIME);
    CHECK(lua.run("getfenv(print)") == FBL_RUNTIME);
    CHECK(lua.error_message().contains("a C function's environment can't be reached"));
    CHECK(lua.run("setfenv(print, {})") == FBL_RUNTIME);
    // A Luau function's, and the caller's, as Luau's own.
    CHECK(lua.run("local function f() return x end setfenv(f, { x = 5 }) assert(f() == 5)\n"
                  "assert(getfenv(1) == _G and getfenv() == _G)") == FBL_OK);
}

TEST_CASE("one script can't take over another's loadstring through a reused runner") {
    fbl_state_options_t options = default_options();
    options.environments = true;
    options.load_string = true;
    const test_state_t lua(options);
    // Script A tries to put its own table in as the runner's globals.
    CHECK(run_in_environment(lua, "_spy = setmetatable({}, { __index = getfenv(0) }) "
                                  "setfenv(0, _spy)") == FBL_RUNTIME);
    CHECK(run_in_environment(lua, "spy = {} setfenv(1, spy)") == FBL_OK);
    // Script B's loaded code writes and reads its own environment.
    CHECK(run_in_environment(lua, "loadstring('token = 1')() assert(token == 1)") == FBL_OK);
    CHECK(run_in_environment(lua, "assert(token == nil)") == FBL_OK);
}

TEST_CASE("loadstring loads into its caller's environment") {
    fbl_state_options_t options = default_options();
    options.load_string = true;
    const test_state_t lua(options);
    CHECK(lua.run("x = 1 assert(loadstring('return x')() == 1) loadstring('y = 2')() "
                  "assert(y == 2)") == FBL_OK);
    CHECK(run_in_environment(lua, "x = 3 assert(loadstring('return x')() == 3) "
                                  "loadstring('z = 4')() assert(z == 4)") == FBL_OK);
    CHECK(run_in_environment(lua, "assert(z == nil and x == 1)") == FBL_OK);
    CHECK(lua.run("local f, e = loadstring('return +') assert(f == nil and e)") == FBL_OK);
}

TEST_CASE("a script's metamethod the program's own get or set runs has the time budget") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    const test_state_t lua(options);
    REQUIRE(lua.run("spin = setmetatable({}, { __index = function() while true do end end, "
                    "__newindex = function() while true do end end })") == FBL_OK);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_get_global(lua.handle, frame, bytes_of("spin"), 4) == FBL_OK);
    REQUIRE(fbl_frame_push_string(lua.handle, frame, bytes_of("x"), 1) == FBL_OK);
    const auto started = std::chrono::steady_clock::now();
    CHECK(fbl_table_get(lua.handle, frame, 0, 1) == FBL_TIMEOUT);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    CHECK(fbl_table_set(lua.handle, frame, 0, 1, 2) == FBL_TIMEOUT);
    fbl_frame_truncate(lua.handle, frame, 0);
    // The globals' too.
    REQUIRE(lua.run("setmetatable(_G, getmetatable(spin))") == FBL_OK);
    CHECK(fbl_frame_get_global(lua.handle, frame, bytes_of("missing"), 7) == FBL_TIMEOUT);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    CHECK(fbl_frame_set_global(lua.handle, frame, bytes_of("late"), 4, 0) == FBL_TIMEOUT);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
    CHECK(fbl_frame_close(lua.handle, frame));
    // The next call runs.
    CHECK(lua.run("local n = 0 for i = 1, 100 do n += i end") == FBL_OK);
}

TEST_CASE("a call's depth and deadline are put back however it ends") {
    fbl_state_options_t options = default_options();
    options.time_budget = 1000000;
    const test_state_t lua(options);
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    try {
        const fbl::entered_t entered(*state);
        CHECK(state->depth == 1);
        CHECK(state->deadline != std::chrono::steady_clock::time_point{});
        throw std::runtime_error("as Luau's resume can, as it starts");
    } catch (const std::runtime_error& thrown) {
        CHECK(std::string_view(thrown.what()).contains("as it starts"));
    }
    CHECK(state->depth == 0);
    CHECK(state->deadline == std::chrono::steady_clock::time_point{});
}

TEST_CASE("a time budget past what the clock holds is no overflow") {
    fbl_state_options_t options = default_options();
    options.time_budget = INT64_MAX;
    const test_state_t lua(options);
    CHECK(lua.run("local n = 0 for i = 1, 1000 do n += i end") == FBL_OK);
}

TEST_CASE("loadstring refuses a source past the memory left, and keeps to the budget") {
    fbl_state_options_t options = default_options();
    options.load_string = true;
    options.memory_limit = int64_t{ 2 } * 1024 * 1024;
    options.time_budget = 20000;
    const test_state_t lua(options);
    CHECK(lua.run("loadstring(string.rep('x', 1200000))") == FBL_RUNTIME);
    CHECK(lua.run("loadstring(string.rep('local a = 1 ', 2))") == FBL_OK);
    CHECK(lua.run("while true do loadstring('return 1') end") == FBL_TIMEOUT);
}

TEST_CASE("freezing reaches every table in the globals' tables") {
    const test_state_t lua;
    REQUIRE(lua.run("Config = { Graphics = { Shadows = true, Modes = { 'low' } } } "
                    "Config.Self = Config") == FBL_OK);
    REQUIRE(fbl_sandbox_freeze(lua.handle) == FBL_OK);
    CHECK(lua.run("Config.Graphics.Shadows = false") == FBL_RUNTIME);
    CHECK(lua.run("table.insert(Config.Graphics.Modes, 'high')") == FBL_RUNTIME);
    CHECK(lua.run("assert(Config.Graphics.Shadows and Config.Self == Config)") == FBL_OK);
    // A script's own tables are its own.
    CHECK(lua.run("local t = {} t.x = 1") == FBL_OK);
}

TEST_CASE("getfenv and setfenv take a function only of the caller's own environment") {
    fbl_state_options_t options = default_options();
    options.environments = true;
    const test_state_t lua(options);
    // Another environment's function, a script's as a module's would be.
    REQUIRE(lua.run("function shared() return 1 end") == FBL_OK);
    CHECK(run_in_environment(lua, "local ok = pcall(getfenv, shared) assert(not ok)") == FBL_OK);
    CHECK(run_in_environment(lua, "local ok = pcall(setfenv, shared, {}) assert(not ok)") ==
          FBL_OK);
    CHECK(run_in_environment(lua, "local function mine() end assert(getfenv(mine) == _G)") ==
          FBL_OK);
}

TEST_CASE("loadstring through pcall loads into the nearest script's environment") {
    fbl_state_options_t options = default_options();
    options.load_string = true;
    const test_state_t lua(options);
    CHECK(run_in_environment(lua, "x = 7 local ok, f = pcall(loadstring, 'return x') "
                                  "assert(ok and f() == 7)") == FBL_OK);
}

TEST_CASE("with a memory limit, a script can't change the collector's settings") {
    fbl_state_options_t options = default_options();
    options.memory_limit = int64_t{ 8 } * 1024 * 1024;
    options.collect_garbage = FBL_COLLECT_FULL;
    const test_state_t lua(options);
    for (const char* setting : { "setgoal", "setstepmul", "setstepsize", "stop" }) {
        CHECK(lua.run(std::string("collectgarbage('") + setting + "', 400)") == FBL_RUNTIME);
    }
    CHECK(lua.run("collectgarbage('collect') collectgarbage('step')") == FBL_OK);
    const test_state_t unlimited([] {
        fbl_state_options_t full = default_options();
        full.collect_garbage = FBL_COLLECT_FULL;
        return full;
    }());
    CHECK(unlimited.run("collectgarbage('setgoal', 150)") == FBL_OK);
}

TEST_CASE("a call whose resume throws as it starts puts its depth back, and the State goes on") {
    fbl_state_options_t options = default_options();
    options.time_budget = 1000000;
    const test_state_t lua(options);
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    state->failing_resume = true;
    CHECK(lua.run("local x = 1") == FBL_MEMORY);
    CHECK(state->depth == 0);
    CHECK(state->deadline == std::chrono::steady_clock::time_point{});
    CHECK(lua.run("local x = 1") == FBL_OK);
    CHECK(fbl_state_close(lua.handle));
}

TEST_CASE("a compile past the time budget is a timeout once it returns") {
    fbl_state_options_t options = default_options();
    options.load_string = true;
    options.time_budget = 1000;
    const test_state_t lua(options);
    // The compile's own call raises it, so a pcall around it sees it, before any safe point after
    // it would.
    std::string source;
    for (int line = 0; line < 200000; line++) {
        source += "local a = 1 ";
    }
    REQUIRE(lua.run("function probe(source) loaded = pcall(loadstring, source) end") == FBL_OK);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_get_global(lua.handle, frame, bytes_of("probe"), 5) == FBL_OK);
    REQUIRE(fbl_frame_push_string(lua.handle, frame, bytes_of(source),
                                  static_cast<int64_t>(source.size())) == FBL_OK);
    CHECK(fbl_call_function(lua.handle, frame, 0, 0) == FBL_TIMEOUT);
    CHECK(fbl_frame_close(lua.handle, frame));
    // The check is a call of its own, which a busy machine's preemption can keep past a
    // millisecond's budget: it runs with none.
    REQUIRE(fbl_state_budget_held(lua.handle, 1) == FBL_OK);
    CHECK(lua.run("assert(loaded == false)") == FBL_OK);
}

TEST_CASE("a time budget is set while no call runs, from the next call on") {
    fbl_state_options_t options = default_options();
    options.time_budget = 0;
    const test_state_t lua(options);
    CHECK(fbl_state_set_budget(0, 1000) == FBL_MISUSE);
    CHECK(fbl_state_set_budget(lua.handle, -1) == FBL_MISUSE);
    CHECK(std::string_view(fbl_core_error()).contains("time budget of -1 microseconds is below 0"));
    // Made with none, it has no watch, which a budget makes.
    const fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    CHECK(state->watch == nullptr);
    REQUIRE(fbl_state_set_budget(lua.handle, 20000) == FBL_OK);
    CHECK(state->watch != nullptr);
    CHECK(lua.run("while true do end") == FBL_TIMEOUT);
    CHECK(lua.error_message().contains("time budget of 20000 microseconds"));
    // A driver's turn has it too, and while one is open it can't be set.
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    CHECK(fbl_state_set_budget(lua.handle, 0) == FBL_MISUSE);
    CHECK(waited_for([&lua] { return fbl_state_turn(lua.handle, 2) == 1; }));
    REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
    // None again: what would pass 20 ms runs.
    REQUIRE(fbl_state_set_budget(lua.handle, 0) == FBL_OK);
    CHECK(lua.run("local started = os.clock() while os.clock() - started < 0.05 do end") == FBL_OK);
}

TEST_CASE("a time budget can't be set inside a call") {
    fbl_state_options_t options = default_options();
    options.time_budget = 1000000;
    const test_state_t lua(options);
    // As inside a call, where the State's depth isn't 0.
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    state->depth++;
    CHECK(fbl_state_set_budget(lua.handle, 1000) == FBL_MISUSE);
    CHECK(std::string_view(fbl_core_error()).contains("only when no call runs"));
    state->depth--;
    CHECK(state->time_budget == std::chrono::microseconds(1000000));
}

TEST_CASE("a call times out while the watchdog waits for another State's later deadline") {
    // The watchdog waits for the first State's deadline, a minute away, as its turn is open; the
    // second's, sooner, wakes it.
    fbl_state_options_t later = default_options();
    later.time_budget = 60000000;
    const test_state_t waiting(later);
    REQUIRE(fbl_state_turn(waiting.handle, 1) == FBL_OK);
    const fbl::state_t* held = fbl::find_state(waiting.handle);
    REQUIRE(held != nullptr);
    // Once it's what the watchdog waits for, the next is sooner.
    REQUIRE(waited_for([held] { return fbl::watchdog_stats().waiting_for == held->armed; }));
    fbl_state_options_t sooner = default_options();
    sooner.time_budget = 20000;
    const test_state_t lua(sooner);
    const auto started = std::chrono::steady_clock::now();
    CHECK(lua.run("while true do end") == FBL_TIMEOUT);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
    CHECK(fbl_state_turn(waiting.handle, 2) == 0);
    REQUIRE(fbl_state_turn(waiting.handle, 0) == FBL_OK);
}

TEST_CASE("a timeout's mark isn't the next call's, nor a later State's") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    for (int made = 0; made < 3; made++) {
        const test_state_t lua(options);
        give_probe(lua);
        const fbl::state_t* state = fbl::find_state(lua.handle);
        REQUIRE(state != nullptr);
        // A new State's watch has no mark.
        probes = 0;
        CHECK(lua.run("probe()") == FBL_OK);
        CHECK((probes == 1 && !probe_marked));
        for (int again = 0; again < 3; again++) {
            CHECK(lua.run("while true do end") == FBL_TIMEOUT);
            // The mark stays, the last call's deadline, and the next call isn't marked by it.
            CHECK(state->watch->expired.load() != INT64_MIN);
            probes = 0;
            CHECK(lua.run("probe() local n = 0 for i = 1, 100000 do n += i end") == FBL_OK);
            CHECK((probes == 1 && !probe_marked));
        }
    }
}

TEST_CASE("the watchdog lets go of the watches of States closed without a call") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    for (int made = 0; made < 200; made++) {
        const test_state_t lua(options);
    }
    const test_state_t last(options);
    CHECK(fbl::watchdog_stats().watches <= 3);
}

TEST_CASE("a driver's turn with a budget past what the clock holds is no overflow") {
    // Past what the clock holds, and a hundred years, which it does: neither is spent, and the
    // watchdog waits for neither by spinning.
    for (const int64_t budget : { INT64_MAX, int64_t{ 100 } * 365 * 24 * 3600 * 1000000 }) {
        fbl_state_options_t options = default_options();
        options.time_budget = budget;
        const test_state_t lua(options);
        REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
        CHECK(fbl_state_turn(lua.handle, 2) == 0);
        const int64_t before = fbl::watchdog_stats().wakes;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(fbl::watchdog_stats().wakes - before <= 2);
        CHECK(fbl_state_turn(lua.handle, 2) == 0);
        REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
    }
}

TEST_CASE("a State's call after another's timeout keeps to its own budget") {
    // A budget of a microsecond times its call out; a State made after, of the longest budget,
    // runs its call to its end, as its own.
    fbl_state_options_t tight_options = default_options();
    tight_options.time_budget = 1;
    const test_state_t tight(tight_options);
    CHECK(tight.run("while true do end") == FBL_TIMEOUT);
    fbl_state_options_t loose_options = default_options();
    loose_options.time_budget = 9223372036854776;
    const test_state_t loose(loose_options);
    const int32_t status = loose.run("local n = 0 for i = 1, 100 do n += i end assert(n == 5050)");
    INFO(loose.error_message());
    CHECK(status == FBL_OK);
}

TEST_CASE("a State made in a closed one's place keeps to its own budget") {
    // As above, the first closed before the second's made, which then has its slot.
    fbl_state_options_t tight_options = default_options();
    tight_options.time_budget = 1;
    fbl_state_options_t loose_options = default_options();
    loose_options.time_budget = 9223372036854776;
    for (int again = 0; again < 20; again++) {
        {
            const test_state_t tight(tight_options);
            CHECK(tight.run("while true do end") == FBL_TIMEOUT);
        }
        const test_state_t loose(loose_options);
        const int32_t status =
            loose.run("local n = 0 for i = 1, 100000 do n += i end assert(n == 5000050000)");
        INFO(loose.error_message());
        CHECK(status == FBL_OK);
    }
}

TEST_CASE("a held time budget times nothing out, and given back, it does") {
    // As the package holds it for its own setup, which runs Luau's code: a microsecond's budget
    // stops none of it, however long it runs.
    fbl_state_options_t options = default_options();
    options.time_budget = 1;
    const test_state_t lua(options);
    REQUIRE(fbl_state_budget_held(lua.handle, 1) == FBL_OK);
    const int32_t status =
        lua.run("local n = 0 for i = 1, 3000000 do n += i end assert(n == 4500001500000)");
    INFO(lua.error_message());
    CHECK(status == FBL_OK);
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    CHECK(fbl_state_budget_held(lua.handle, 0) == FBL_MISUSE);
    REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
    REQUIRE(fbl_state_budget_held(lua.handle, 0) == FBL_OK);
    CHECK(lua.run("while true do end") == FBL_TIMEOUT);
    CHECK(fbl_state_budget_held(0, 1) == FBL_MISUSE);
}

TEST_CASE("a thread's processor time counts its work, not its waits") {
    // Busy for 40 ms of the clock's, it's had some of the processor, and no more than the clock's.
    const int64_t started = fbl::thread_cpu_ticks();
    const auto began = std::chrono::steady_clock::now();
    const auto until = began + std::chrono::milliseconds(40);
    while (std::chrono::steady_clock::now() < until) {}
    const auto busy = cpu_since(started);
    const auto passed = std::chrono::steady_clock::now() - began;
    CHECK(busy > std::chrono::nanoseconds(0));
    CHECK(busy <= passed + std::chrono::milliseconds(16));
    const int64_t rested = fbl::thread_cpu_ticks();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(cpu_since(rested) < std::chrono::milliseconds(20));
}

TEST_CASE("a CPU time budget doesn't count what its thread waits, and stops its work") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    options.cpu_budget = true;
    const test_state_t lua(options);
    give_nap(lua);
    // 200 ms of the clock's, but none of the processor's.
    CHECK(lua.run("nap() nap()") == FBL_OK);
    // Work is stopped, after a wait as before one, by the thread's time.
    const int64_t started = fbl::thread_cpu_ticks();
    CHECK(lua.run("nap() while true do end") == FBL_TIMEOUT);
    CHECK(lua.error_message().contains("time budget of 20000 microseconds"));
    CHECK(cpu_since(started) >= std::chrono::milliseconds(15));
    CHECK(lua.run("while true do pcall(function() while true do end end) end") == FBL_TIMEOUT);
    // The clock's budget, set again, counts the waits.
    REQUIRE(fbl_state_set_cpu_budget(lua.handle, 0) == FBL_OK);
    CHECK(lua.run("nap() nap()") == FBL_TIMEOUT);
}

TEST_CASE("a CPU time budget is set while no call runs, and a driver's turn counts it") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    const test_state_t lua(options);
    CHECK(fbl_state_set_cpu_budget(0, 1) == FBL_MISUSE);
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    state->depth++;
    CHECK(fbl_state_set_cpu_budget(lua.handle, 1) == FBL_MISUSE);
    CHECK(std::string_view(fbl_core_error()).contains("only when no call runs"));
    state->depth--;
    CHECK(!state->cpu_budget);
    REQUIRE(fbl_state_set_cpu_budget(lua.handle, 1) == FBL_OK);
    CHECK(state->cpu_budget);
    // A turn whose thread waits past the clock's deadline hasn't spent it, and its deadline moves
    // on; one whose thread works past it has.
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    const auto first = state->deadline;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(fbl_state_turn(lua.handle, 2) == 0);
    CHECK(state->deadline > first);
    spin(std::chrono::milliseconds(40));
    CHECK(fbl_state_turn(lua.handle, 2) == 1);
    REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
}

TEST_CASE("a CPU time budget reads the thread's time only past the clock's deadline") {
    fbl_state_options_t options = default_options();
    options.time_budget = 20000;
    options.cpu_budget = true;
    const test_state_t lua(options);
    const fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    // Calls inside their budget read nothing.
    for (int i = 0; i < 1000; i++) {
        REQUIRE(lua.run("local n = 0 for i = 1, 100 do n += i end") == FBL_OK);
    }
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    CHECK(fbl_state_turn(lua.handle, 2) == 0);
    REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
    CHECK(state->cpu_reads == 0);
    // A call that works on has its budget again from the clock's deadline, and no more: at least
    // its budget, and at most twice it, with the watchdog's lateness each time.
    const int64_t started = fbl::thread_cpu_ticks();
    CHECK(lua.run("while true do end") == FBL_TIMEOUT);
    const auto used = cpu_since(started);
    CHECK(used >= std::chrono::milliseconds(15));
    CHECK(used < std::chrono::milliseconds(100));
    CHECK(state->cpu_reads > 0);
    // The next call counts from its own deadline, not the last's.
    give_nap(lua);
    CHECK(lua.run("nap() for i = 1, 100000 do end") == FBL_OK);
}

TEST_CASE("a CPU time budget past what the clock holds is no overflow") {
    fbl_state_options_t options = default_options();
    options.time_budget = INT64_MAX;
    options.cpu_budget = true;
    const test_state_t lua(options);
    CHECK(lua.run("local n = 0 for i = 1, 1000 do n += i end") == FBL_OK);
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    CHECK(fbl_state_turn(lua.handle, 2) == 0);
    REQUIRE(fbl_state_turn(lua.handle, 0) == FBL_OK);
}
