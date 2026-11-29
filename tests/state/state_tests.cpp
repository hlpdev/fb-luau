#include "fbl.h"
#include "state/state.hpp"
#include "support.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

// LeakSanitizer, in an address-sanitized build: GCC says so by a macro, and Clang by a feature.
#ifdef __SANITIZE_ADDRESS__
#define FBL_TEST_LEAK_CHECKED 1
#elifdef __has_feature
#if __has_feature(address_sanitizer)
#define FBL_TEST_LEAK_CHECKED 1
#endif
#endif
#ifdef FBL_TEST_LEAK_CHECKED
#include <sanitizer/lsan_interface.h>
#endif

TEST_CASE("a State is made, used, and closed, and every byte it held comes back") {
    const int64_t before = fbl::memory_of_all_states();
    {
        const test_state_t lua;
        CHECK(fbl_state_memory(lua.handle) > 0);
        CHECK(fbl::memory_of_all_states() > before);
        CHECK(lua.run("x = string.rep('a', 100000)") == FBL_OK);
    }
    CHECK(fbl::memory_of_all_states() == before);
}

TEST_CASE("a State's options are checked") {
    fbl_state_options_t options = default_options();
    int32_t status = FBL_OK;
    CHECK(fbl_state_new(nullptr, &status) == 0);
    CHECK(status == FBL_MISUSE);
    options.memory_limit = -1;
    CHECK(fbl_state_new(&options, &status) == 0);
    CHECK(status == FBL_MISUSE);
    CHECK(std::string_view(fbl_core_error()).contains("below 0"));
    options = default_options();
    options.optimization = 3;
    CHECK(fbl_state_new(&options, &status) == 0);
    CHECK(status == FBL_MISUSE);
}

TEST_CASE("a State too small for its limit isn't made") {
    fbl_state_options_t options = default_options();
    options.memory_limit = 1000;
    int32_t status = FBL_OK;
    const int64_t before = fbl::memory_of_all_states();
    CHECK(fbl_state_new(&options, &status) == 0);
    CHECK(status == FBL_MEMORY);
    CHECK(fbl::memory_of_all_states() == before);
}

TEST_CASE("a closed State's handle is refused, even once its slot holds another") {
    test_state_t first;
    const uint64_t handle = first.handle;
    REQUIRE(fbl_state_close(handle));
    first.handle = 0;
    CHECK_FALSE(fbl_state_close(handle));
    CHECK(fbl_state_memory(handle) == -1);
    CHECK(std::string_view(fbl_core_error()) == "the State is closed");
    const test_state_t second;
    CHECK(second.handle != handle);
    CHECK(fbl_state_memory(handle) == -1);
    CHECK(fbl_state_memory(second.handle) > 0);
}

TEST_CASE("a handle of another kind, or none, is refused") {
    CHECK(fbl_state_memory(0) == -1);
    CHECK(fbl_state_memory(0x100000002ULL) == -1);
    CHECK(std::string_view(fbl_core_error()).contains("isn't a State's handle"));
}

TEST_CASE("a State is only its own thread's") {
    const test_state_t lua;
    int64_t memory = 0;
    std::string error;
    std::thread other([&] {
        memory = fbl_state_memory(lua.handle);
        error = fbl_core_error();
    });
    other.join();
    CHECK(memory == -1);
    CHECK(error.contains("another thread's"));
}

TEST_CASE("a State with a frame the program left open closes, the frame with it") {
    int32_t status = FBL_OTHER;
    const fbl_state_options_t options = default_options();
    const uint64_t handle = fbl_state_new(&options, &status);
    REQUIRE(handle != 0);
    const int32_t frame = fbl_frame_open(handle);
    REQUIRE(frame == 0);
    REQUIRE(fbl_frame_push_number(handle, frame, 1) == FBL_OK);
    CHECK(fbl_state_close(handle));
    CHECK_FALSE(fbl_frame_close(handle, frame));
    CHECK(fbl_frame_count(handle, frame) == -1);
}

TEST_CASE("a driver's turn begins once, ends once, and a State closes with one left open") {
    {
        const test_state_t lua;
        CHECK(fbl_state_turn(lua.handle, 3) == 0);
        REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
        CHECK(fbl_state_turn(lua.handle, 3) == 1);
        CHECK(fbl_state_turn(lua.handle, 1) == FBL_MISUSE);
        CHECK(fbl_state_turn(lua.handle, 0) == FBL_OK);
        CHECK(fbl_state_turn(lua.handle, 0) == FBL_MISUSE);
        CHECK(fbl_state_turn(lua.handle, 3) == 0);
        CHECK(fbl_state_turn(lua.handle, 4) == FBL_MISUSE);
        CHECK(fbl_state_turn(0, 2) == -1);
    }
    // Found by the API's fuzzer: a turn left open made the State one that never closed.
    test_state_t lua;
    REQUIRE(fbl_state_turn(lua.handle, 1) == FBL_OK);
    CHECK(fbl_state_close(lua.handle));
    lua.handle = 0;
    CHECK(fbl_state_count(1) == 0);
}

TEST_CASE("a slot whose generations are spent is retired, so no handle names two States") {
    int32_t status = FBL_OTHER;
    const fbl_state_options_t options = default_options();
    const uint64_t first = fbl_state_new(&options, &status);
    REQUIRE(first != 0);
    fbl::set_generation(first, 0xFFFFFFU);
    REQUIRE(fbl::find_state(first) == nullptr);
    // The State's handle is its new one now: its slot, its last generation, and a State's kind.
    const uint64_t last = ((first >> 32U) << 32U) | (uint64_t{ 0xFFFFFFU } << 8U) | 1U;
    REQUIRE(fbl::find_state(last) != nullptr);
    REQUIRE(fbl_state_close(last));
    // Its slot isn't used again, so the next State's handle is another slot's.
    const uint64_t next = fbl_state_new(&options, &status);
    REQUIRE(next != 0);
    CHECK((next >> 32U) != (last >> 32U));
    CHECK(fbl::find_state(last) == nullptr);
    CHECK(fbl_state_close(next));
}

TEST_CASE("a stale handle another thread asks with is refused while States close and open") {
    int32_t status = FBL_OTHER;
    const fbl_state_options_t options = default_options();
    const uint64_t stale = fbl_state_new(&options, &status);
    REQUIRE(fbl_state_close(stale));
    std::atomic<bool> done{ false };
    std::atomic<int64_t> answered{ 0 };
    std::thread asker([&] {
        while (!done.load()) {
            if (fbl_state_memory(stale) == -1) {
                answered++;
            }
        }
    });
    for (int round = 0; round < 200; round++) {
        const uint64_t made = fbl_state_new(&options, &status);
        REQUIRE(made != 0);
        CHECK(fbl_state_close(made));
    }
    done.store(true);
    asker.join();
    CHECK(answered.load() > 0);
}

TEST_CASE("what a frame's functions give for a slot or frame that isn't there is -1") {
    const test_state_t lua;
    CHECK(fbl_frame_count(lua.handle, 3) == -1);
    CHECK(fbl_frame_type(lua.handle, 3, 0) == -1);
    CHECK(fbl_frame_open(0) == -1);
}

TEST_CASE("a script past the memory limit gets an error, and the State goes on") {
    fbl_state_options_t options = default_options();
    options.memory_limit = int64_t{ 1024 } * 1024;
    const test_state_t lua(options);
    CHECK(lua.run("local parts = {} for i = 1, 1e7 do parts[i] = string.rep('x', 100) .. i end") ==
          FBL_MEMORY);
    CHECK(lua.error_message() == "not enough memory");
    CHECK(fbl_state_memory(lua.handle) <= options.memory_limit);
    CHECK(fbl_state_collect(lua.handle) == FBL_OK);
    CHECK(lua.run("small = 1 + 1") == FBL_OK);
}

TEST_CASE("Luau's own libraries are open, the flags' among them") {
    const test_state_t lua;
    CHECK(lua.run("assert(type(string.format) == 'function')") == FBL_OK);
    CHECK(lua.run("assert(type(integer) == 'table')") == FBL_OK);
}

TEST_CASE("an error with no value never gives its slot to another reference") {
    const test_state_t lua;
    // Before any error, there's no value.
    int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_state_error_value(lua.handle, frame) == FBL_OK);
    CHECK(fbl_frame_type(lua.handle, frame, 0) == FBL_TYPE_NIL);
    CHECK(fbl_frame_close(lua.handle, frame));
    CHECK(lua.run("error(nil)") == FBL_RUNTIME);
    frame = fbl_frame_open(lua.handle);
    std::vector<int32_t> refs;
    for (int index = 0; index < 100; index++) {
        REQUIRE(fbl_frame_push_number(lua.handle, frame, index) == FBL_OK);
        int32_t ref = 0;
        REQUIRE(fbl_ref_new(lua.handle, frame, 0, &ref) == FBL_OK);
        refs.push_back(ref);
        fbl_frame_truncate(lua.handle, frame, 0);
    }
    CHECK(fbl_frame_close(lua.handle, frame));
    CHECK(lua.run("error('another')") == FBL_RUNTIME);
    frame = fbl_frame_open(lua.handle);
    for (size_t index = 0; index < refs.size(); index++) {
        REQUIRE(fbl_ref_push(lua.handle, frame, refs[index]) == FBL_OK);
        double value = -1;
        CHECK(fbl_frame_number(lua.handle, frame, 0, &value));
        CHECK(value == static_cast<double>(index));
        fbl_frame_truncate(lua.handle, frame, 0);
    }
    CHECK(fbl_frame_close(lua.handle, frame));
}

TEST_CASE("with a memory limit, garbage alone doesn't reach it") {
    fbl_state_options_t options = default_options();
    options.memory_limit = int64_t{ 4 } * 1024 * 1024;
    const test_state_t lua(options);
    // What's live is 60% of the limit, and a loop makes ten times the limit in garbage.
    REQUIRE(lua.run("kept = buffer.create(2500000)") == FBL_OK);
    CHECK(lua.run("for i = 1, 4000 do local t = table.create(1000, i) end") == FBL_OK);
}

TEST_CASE("after a call meets the memory limit, a call that needs little runs") {
    fbl_state_options_t options = default_options();
    options.memory_limit = int64_t{ 2 } * 1024 * 1024;
    const test_state_t lua(options);
    CHECK(lua.run("local t = {} for i = 1, 1e7 do t[i] = { i } end") == FBL_MEMORY);
    CHECK(lua.run("local t = { 1, 2, 3 } assert(#t == 3)") == FBL_OK);
}

TEST_CASE("an error at the memory limit keeps every reference its own") {
    fbl_state_options_t options = default_options();
    options.memory_limit = int64_t{ 4 } * 1024 * 1024;
    const test_state_t lua(options);
    int32_t frame = fbl_frame_open(lua.handle);
    std::vector<int32_t> refs;
    for (int index = 0; index < 100; index++) {
        REQUIRE(fbl_frame_push_number(lua.handle, frame, index) == FBL_OK);
        int32_t ref = 0;
        REQUIRE(fbl_ref_new(lua.handle, frame, 0, &ref) == FBL_OK);
        refs.push_back(ref);
        fbl_frame_truncate(lua.handle, frame, 0);
    }
    CHECK(fbl_frame_close(lua.handle, frame));
    // The limit at what it holds, so the errors' sets meet it.
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    state->memory_limit = state->memory_used;
    for (int attempt = 0; attempt < 5; attempt++) {
        CHECK(lua.run("error(nil)") != FBL_OK);
        CHECK(lua.run("error({})") != FBL_OK);
    }
    state->memory_limit = int64_t{ 4 } * 1024 * 1024;
    frame = fbl_frame_open(lua.handle);
    for (size_t index = 0; index < refs.size(); index++) {
        REQUIRE(fbl_ref_push(lua.handle, frame, refs[index]) == FBL_OK);
        double value = -1;
        CHECK(fbl_frame_number(lua.handle, frame, 0, &value));
        CHECK(value == static_cast<double>(index));
        fbl_frame_truncate(lua.handle, frame, 0);
    }
    CHECK(fbl_frame_close(lua.handle, frame));
}

namespace {

// What a script nesting C calls meets on a thread of `stack` bytes of native stack.
struct nested_t {
    int32_t status = FBL_OK;
    std::string error;
};

// Whether nest runs its script inside a driver's turn, as a program's tick resumes its threads.
bool nest_in_turn = false;

void nest(nested_t* result) {
    const fbl_state_options_t options = default_options();
    int32_t made = FBL_OTHER;
    const uint64_t state = fbl_state_new(&options, &made);
    if (state == 0) {
        result->status = made;
        return;
    }
    const std::string_view source = "local function deep(n) if n == 0 then return end "
                                    "string.gsub('x', 'x', function() deep(n - 1) end) end "
                                    "deep(190)";
    const int32_t frame = fbl_frame_open(state);
    result->status = fbl_load_source(state, frame, bytes_of(source),
                                     static_cast<int64_t>(source.size()), "=nest");
    const bool turned = nest_in_turn && fbl_state_turn(state, 1) == FBL_OK;
    if (result->status == FBL_OK) {
        result->status = fbl_call_function(state, frame, 0, 0);
    }
    if (turned) {
        fbl_state_turn(state, 0);
    }
    int64_t length = 0;
    const uint8_t* message = fbl_state_error_message(state, &length);
    if (message != nullptr) {
        result->error = text_of(message, length);
    }
    fbl_frame_close(state, frame);
    fbl_state_close(state);
}

// Runs nest on a thread of its own with `stack` bytes of native stack, reserved, as a platform's
// thread made with less than its default has: the reservation on Windows, where winpthreads'
// stack size is only what's committed first.
bool nested_on(size_t stack, nested_t& result) {
#ifdef _WIN32
    HANDLE thread = CreateThread(
        nullptr, stack,
        [](void* out) -> DWORD {
            nest(static_cast<nested_t*>(out));
            return 0;
        },
        &result, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread == nullptr) {
        return false;
    }
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return true;
#else
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) {
        return false;
    }
    pthread_t thread{};
    const bool made = pthread_attr_setstacksize(&attributes, stack) == 0 &&
                      pthread_create(
                          &thread, &attributes,
                          [](void* out) -> void* {
                              nest(static_cast<nested_t*>(out));
                              return nullptr;
                          },
                          &result) == 0;
    pthread_attr_destroy(&attributes);
    return made && pthread_join(thread, nullptr) == 0;
#endif
}

} // namespace

TEST_CASE("a script nesting C calls on a small stack meets the guard's error, not a crash") {
    // 256 KB, of which the guard leaves its 128 KB to the program: 190 levels of string.gsub's
    // callbacks need more than the other 128 KB in any build whose level takes over 700 bytes
    // (a Release build's on Linux takes about 2 KB, a Debug build's several), so what stops them
    // is the guard, short of Luau's 200 C calls, whatever a build's frames are. 512 KB held 190
    // of a Release build's levels without it.
    nested_t result;
    REQUIRE(nested_on(size_t{ 256 } * 1024, result));
    INFO(result.error);
    CHECK(result.status == FBL_RUNTIME);
    CHECK(result.error.contains("deeper than the program's native stack holds"));
}

TEST_CASE("a script nesting C calls in a driver's turn meets the guard's error, not a crash") {
    // As above, but the call is inside a turn, so it isn't the outermost: the turn's floor guards
    // it.
    nest_in_turn = true;
    nested_t result;
    const bool ran = nested_on(size_t{ 256 } * 1024, result);
    nest_in_turn = false;
    REQUIRE(ran);
    INFO(result.error);
    CHECK(result.status == FBL_RUNTIME);
    CHECK(result.error.contains("deeper than the program's native stack holds"));
}

namespace {

// The calling thread, as the system numbers it, which it gives a later thread once this one ends.
uint64_t system_thread() {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): pthread_t, as a number.
    return reinterpret_cast<uint64_t>(pthread_self());
#endif
}

} // namespace

TEST_CASE("a State its thread left open isn't a later thread's of the same id") {
    uint64_t handle = 0;
    uint64_t made_on = 0;
    std::thread([&] {
#ifdef FBL_TEST_LEAK_CHECKED
        // The State is no one's once its thread ends, so nothing can close it: it's left open on
        // purpose, which LeakSanitizer isn't to count.
        const __lsan::ScopedDisabler unchecked;
#endif
        const fbl_state_options_t options = default_options();
        int32_t status = FBL_OTHER;
        handle = fbl_state_new(&options, &status);
        made_on = system_thread();
    }).join();
    REQUIRE(handle != 0);
    CHECK(fbl::is_ownerless(handle));
    // Threads, until the system gives one the ended thread's id, as it may.
    bool reused = false;
    bool found = false;
    for (int tried = 0; tried < 2000 && !reused; tried++) {
        std::thread([&] {
            if (system_thread() == made_on) {
                reused = true;
                found = fbl::find_state(handle) != nullptr;
            }
        }).join();
    }
    if (!reused) {
        WARN("no thread was given the ended thread's id");
        return;
    }
    CHECK_FALSE(found);
}
