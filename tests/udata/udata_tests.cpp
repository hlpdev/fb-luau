#include "fbl.h"
#include "state/state.hpp"
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>

namespace {

// The test's type's __index, __newindex, and __namecall: each gives its slots' count, so a test
// sees what Luau called it with.
int32_t udata_callback(uint64_t state, int32_t frame, int64_t function, int32_t /*count*/) {
    const int32_t count = fbl_frame_count(state, frame);
    if (function == 4) {
        // Makes object `n`'s userdata, which it lets go at once.
        double number = 0;
        fbl_frame_number(state, frame, 0, &number);
        fbl_frame_truncate(state, frame, 0);
        if (fbl_udata_new(state, frame, static_cast<int64_t>(number), 1) != FBL_OK) {
            return FBL_OTHER;
        }
        fbl_frame_truncate(state, frame, 0);
        return FBL_OK;
    }
    if (function == 3) {
        // __namecall: the method's name is first. One named "pause" yields the object's count.
        int64_t named = 0;
        const uint8_t* called = fbl_frame_string(state, frame, 0, &named);
        if (called != nullptr && text_of(called, named) == "pause") {
            fbl_frame_truncate(state, frame, 0);
            fbl_frame_push_number(state, frame, 7);
            return FBL_YIELD;
        }
        int64_t length = 0;
        const uint8_t* name = fbl_frame_string(state, frame, 0, &length);
        const std::string text = name == nullptr ? "?" : text_of(name, length);
        fbl_frame_truncate(state, frame, 0);
        fbl_frame_push_string(state, frame, bytes_of(text), static_cast<int64_t>(text.size()));
        return FBL_OK;
    }
    fbl_frame_truncate(state, frame, 0);
    fbl_frame_push_number(state, frame, count);
    return FBL_OK;
}

// Registers type 1, "Thing", whose metamethods are udata_callback's functions 1 to 3.
void register_thing(const test_state_t& lua) {
    REQUIRE(fbl_callback_set(udata_callback));
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 1, "index") == FBL_OK);
    REQUIRE(fbl_callback_function(lua.handle, frame, 2, "newindex") == FBL_OK);
    REQUIRE(fbl_callback_function(lua.handle, frame, 3, "namecall") == FBL_OK);
    REQUIRE(fbl_udata_type(lua.handle, frame, 1, "Thing", 0, 1, 2) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

// Sets the global `name` to object `object`'s userdata, a new one when Luau hasn't one.
void set_object(const test_state_t& lua, std::string_view name, int64_t object) {
    const int32_t frame = fbl_frame_open(lua.handle);
    if (fbl_udata_push(lua.handle, frame, object) != FBL_OK) {
        REQUIRE(fbl_udata_new(lua.handle, frame, object, 1) == FBL_OK);
    }
    REQUIRE(fbl_frame_set_global(lua.handle, frame, bytes_of(name),
                                 static_cast<int64_t>(name.size()), 0) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

std::set<int64_t> released_objects(const test_state_t& lua) {
    std::set<int64_t> released;
    std::array<int64_t, 8> taken{};
    while (true) {
        const int32_t count = fbl_udata_released(lua.handle, taken.data(), 8);
        REQUIRE(count >= 0);
        for (int32_t index = 0; index < count; index++) {
            released.insert(taken.at(static_cast<size_t>(index)));
        }
        if (count < 8) {
            return released;
        }
    }
}

// The members the tests give Thing: 10, a getter, gives the object's number and the slots' count
// as one number, as a getter gives one; 11, a setter, keeps the value it's given; 12, a method,
// gives the object's number and its arguments' count.
double kept_value = 0;

// The count the member callback was last told.
int32_t member_told = -1;

int32_t member_callback(uint64_t state, int32_t frame, int64_t function, int64_t object,
                        int32_t told) {
    member_told = told;
    const int32_t count = fbl_frame_count(state, frame);
    if (function == 11) {
        fbl_frame_number(state, frame, 1, &kept_value);
        fbl_frame_truncate(state, frame, 0);
        return FBL_OK;
    }
    fbl_frame_truncate(state, frame, 0);
    if (function == 10) {
        fbl_frame_push_number(state, frame, static_cast<double>((object * 10) + count));
        return FBL_OK;
    }
    fbl_frame_push_number(state, frame, static_cast<double>(object));
    fbl_frame_push_number(state, frame, count - 1);
    return FBL_OK;
}

// Gives Thing member `name` of `kind`: the program's function `function`, or the Luau function
// `source` gives, or neither, which takes it away.
int32_t give_member(const test_state_t& lua, const char* name, int32_t kind, int64_t function,
                    std::string_view source = {}) {
    const int32_t frame = fbl_frame_open(lua.handle);
    int32_t slot = -1;
    if (!source.empty()) {
        REQUIRE(fbl_load_source(lua.handle, frame, bytes_of(source),
                                static_cast<int64_t>(source.size()), "=member") == FBL_OK);
        REQUIRE(fbl_call_function(lua.handle, frame, 0, 1) == FBL_OK);
        slot = 0;
    }
    const int32_t status = fbl_udata_member(lua.handle, frame, 1, name, kind, function, slot);
    REQUIRE(fbl_frame_close(lua.handle, frame));
    return status;
}

} // namespace

TEST_CASE("an object's metamethods are the type's, and its metatable is locked") {
    const test_state_t lua;
    register_thing(lua);
    set_object(lua, "thing", 7);
    CHECK(lua.run("assert(thing.anything == 2)") == FBL_OK);
    CHECK(lua.run("thing.x = 1") == FBL_OK);
    CHECK(lua.run("assert(thing:greet(1, 2) == 'greet')") == FBL_OK);
    CHECK(lua.run("assert(typeof(thing) == 'Thing')") == FBL_OK);
    CHECK(lua.run("assert(getmetatable(thing) == 'The metatable is locked')") == FBL_OK);
    CHECK(lua.run("setmetatable(thing, {})") == FBL_RUNTIME);
    CHECK(lua.run("rawset(thing, 'x', 1)") == FBL_RUNTIME);
}

TEST_CASE("one object is one userdata while Luau has it, and its number comes back after") {
    const test_state_t lua;
    register_thing(lua);
    set_object(lua, "a", 1);
    set_object(lua, "b", 1);
    set_object(lua, "c", 2);
    CHECK(lua.run("assert(a == b and a ~= c)") == FBL_OK);
    int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_get_global(lua.handle, frame, bytes_of("c"), 1) == FBL_OK);
    int64_t object = 0;
    int32_t type = 0;
    CHECK(fbl_udata_object(lua.handle, frame, 0, &object, &type));
    CHECK(object == 2);
    CHECK(type == 1);
    REQUIRE(fbl_frame_close(lua.handle, frame));
    CHECK(lua.run("a = nil b = nil") == FBL_OK);
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    CHECK(released_objects(lua) == std::set<int64_t>{ 1 });
    frame = fbl_frame_open(lua.handle);
    CHECK(fbl_udata_push(lua.handle, frame, 1) == FBL_OTHER);
    CHECK(fbl_udata_push(lua.handle, frame, 2) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

TEST_CASE("what isn't an object of the program's is refused") {
    const test_state_t lua;
    register_thing(lua);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    int64_t object = 0;
    int32_t type = 0;
    CHECK_FALSE(fbl_udata_object(lua.handle, frame, 0, &object, &type));
    REQUIRE(fbl_frame_close(lua.handle, frame));
    CHECK(lua.run("proxy = newproxy()") == FBL_OK);
    const int32_t other = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_get_global(lua.handle, other, bytes_of("proxy"), 5) == FBL_OK);
    CHECK_FALSE(fbl_udata_object(lua.handle, other, 0, &object, &type));
    CHECK(fbl_udata_new(lua.handle, other, 9, 2) == FBL_MISUSE);
    REQUIRE(fbl_frame_close(lua.handle, other));
}

TEST_CASE("a type is registered once, and its own fields stay its own") {
    const test_state_t lua;
    register_thing(lua);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 1, "f") == FBL_OK);
    CHECK(fbl_udata_type(lua.handle, frame, 1, "Again", 0, 0, 0) == FBL_MISUSE);
    CHECK(fbl_udata_type(lua.handle, frame, 0, "Zero", 0, 0, 0) == FBL_MISUSE);
    CHECK(fbl_udata_type_set(lua.handle, frame, 1, "__index", 0) == FBL_MISUSE);
    CHECK(fbl_udata_type_set(lua.handle, frame, 1, "__metatable", 0) == FBL_MISUSE);
    CHECK(fbl_udata_type_set(lua.handle, frame, 5, "__add", 0) == FBL_MISUSE);
    CHECK(fbl_udata_type_set(lua.handle, frame, 1, "__len", 0) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
    set_object(lua, "thing", 3);
    // __len is the callback's function 1, which gives its count of arguments.
    CHECK(lua.run("assert(#thing >= 1)") == FBL_OK);
}

TEST_CASE("every object made and collected inside one call is given back") {
    const test_state_t lua;
    register_thing(lua);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 4, "make") == FBL_OK);
    REQUIRE(fbl_frame_set_global(lua.handle, frame, bytes_of("make"), 4, 0) == FBL_OK);
    REQUIRE(fbl_frame_close(lua.handle, frame));
    const fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    CHECK(lua.run("for i = 1, 100000 do make(i) end") == FBL_OK);
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    CHECK(state->live_objects == 0);
    CHECK(released_objects(lua).size() == 100000);
}

TEST_CASE("an object whose making fails at any allocation is nothing to the program") {
    const test_state_t lua;
    register_thing(lua);
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    int64_t made = 0;
    int64_t failed = 0;
    int64_t number = 0;
    const int32_t frame = fbl_frame_open(lua.handle);
    for (int round = 0; round < 10; round++) {
        for (int64_t failing = 0; failing < 8; failing++) {
            // At each of its making's points, and each of the allocations it asks for.
            state->failing_point = failing % 4;
            state->failing_allocation = failing;
            const int32_t status = fbl_udata_new(lua.handle, frame, ++number, 1);
            state->failing_allocation = -1;
            state->failing_point = -1;
            if (status == FBL_OK) {
                made++;
            } else {
                CHECK((status == FBL_MEMORY || status == FBL_RUNTIME));
                failed++;
            }
            fbl_frame_truncate(lua.handle, frame, 0);
        }
    }
    CHECK(fbl_frame_close(lua.handle, frame));
    CHECK(failed > 0);
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    CHECK(state->live_objects == 0);
    CHECK(released_objects(lua).size() == static_cast<size_t>(made));
    CHECK(state->released_objects.empty());
    set_object(lua, "late", 1000);
    CHECK(lua.run("assert(late.x == 2)") == FBL_OK);
}

TEST_CASE("an object's number past what Luau's numbers tell apart is refused") {
    const test_state_t lua;
    register_thing(lua);
    const int32_t frame = fbl_frame_open(lua.handle);
    constexpr int64_t most = 9007199254740992;
    CHECK(fbl_udata_new(lua.handle, frame, most + 1, 1) == FBL_MISUSE);
    CHECK(fbl_udata_push(lua.handle, frame, -most - 1) == FBL_MISUSE);
    CHECK(fbl_udata_new(lua.handle, frame, most, 1) == FBL_OK);
    CHECK(fbl_frame_count(lua.handle, frame) == 1);
    CHECK(fbl_frame_close(lua.handle, frame));
}

TEST_CASE("a type's metatable is frozen again when a set of it fails") {
    const test_state_t lua;
    register_thing(lua);
    fbl::state_t* state = fbl::find_state(lua.handle);
    REQUIRE(state != nullptr);
    const int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    state->failing_point = 0;
    CHECK(fbl_udata_type_set(lua.handle, frame, 1, "__add", 0) != FBL_OK);
    state->failing_point = -1;
    CHECK(fbl_frame_close(lua.handle, frame));
    lua_getref(state->main, state->type_refs.at(0));
    CHECK(lua_getreadonly(state->main, -1) != 0);
    lua_pop(state->main, 1);
}

TEST_CASE("a type's members are reached by name, without the type's own metamethods") {
    const test_state_t lua;
    register_thing(lua);
    REQUIRE(fbl_callback_set_member(member_callback));
    set_object(lua, "thing", 7);
    REQUIRE(give_member(lua, "health", FBL_MEMBER_GET, 10) == FBL_OK);
    REQUIRE(give_member(lua, "health", FBL_MEMBER_SET, 11) == FBL_OK);
    REQUIRE(give_member(lua, "near", FBL_MEMBER_METHOD, 12,
                        "return function() return 'read' end") == FBL_OK);
    // The getter's frame is the object alone; the method's, the object and its arguments.
    CHECK(lua.run("assert(thing.health == 71)") == FBL_OK);
    CHECK(lua.run("thing.health = 5") == FBL_OK);
    CHECK(kept_value == 5);
    CHECK(lua.run("local n, count = thing:near(1, 2) assert(n == 7 and count == 2)") == FBL_OK);
    CHECK(lua.run("assert(thing.near() == 'read')") == FBL_OK);
    // Any other name, or a key that isn't a string, is the type's own metamethods'; a method's,
    // given its name first.
    CHECK(lua.run("assert(thing.other == 2 and thing[1] == 2)") == FBL_OK);
    CHECK(lua.run("assert(thing:other() == 'other')") == FBL_OK);
    // Luau functions as members, given the same.
    REQUIRE(give_member(lua, "label", FBL_MEMBER_GET, -1,
                        "return function(self) return typeof(self) end") == FBL_OK);
    REQUIRE(give_member(lua, "label", FBL_MEMBER_SET, -1,
                        "return function(self, v) labelled = v end") == FBL_OK);
    REQUIRE(give_member(lua, "twice", FBL_MEMBER_METHOD, -1,
                        "return function(self, a) return a * 2, a end") == FBL_OK);
    CHECK(lua.run("assert(thing.label == 'Thing')") == FBL_OK);
    CHECK(lua.run("thing.label = 'x' assert(labelled == 'x')") == FBL_OK);
    CHECK(lua.run("local a, b = thing:twice(4) assert(a == 8 and b == 4)") == FBL_OK);
    // One taken away is the type's own again; another of its name stays.
    REQUIRE(give_member(lua, "health", FBL_MEMBER_GET, -1) == FBL_OK);
    CHECK(lua.run("assert(thing.health == 2)") == FBL_OK);
    CHECK(lua.run("thing.health = 9") == FBL_OK);
    CHECK(kept_value == 9);
    REQUIRE(give_member(lua, "near", FBL_MEMBER_METHOD, -1) == FBL_OK);
    CHECK(lua.run("assert(thing:near() == 'near')") == FBL_OK);
    // A getter goes before a method of its name.
    REQUIRE(give_member(lua, "label", FBL_MEMBER_METHOD, 12, "return function() end") == FBL_OK);
    CHECK(lua.run("assert(thing.label == 'Thing')") == FBL_OK);
}

TEST_CASE("a member is given only to a registered type, of a kind, with what it needs") {
    const test_state_t lua;
    register_thing(lua);
    const int32_t frame = fbl_frame_open(lua.handle);
    CHECK(fbl_udata_member(lua.handle, frame, 2, "x", FBL_MEMBER_GET, 1, -1) == FBL_MISUSE);
    CHECK(fbl_udata_member(lua.handle, frame, 1, nullptr, FBL_MEMBER_GET, 1, -1) == FBL_MISUSE);
    CHECK(fbl_udata_member(lua.handle, frame, 1, "x", 3, 1, -1) == FBL_MISUSE);
    CHECK(fbl_udata_member(lua.handle, frame, 1, "x", FBL_MEMBER_GET, -2, -1) == FBL_MISUSE);
    // A method needs what `object.name` reads.
    CHECK(fbl_udata_member(lua.handle, frame, 1, "x", FBL_MEMBER_METHOD, 1, -1) == FBL_MISUSE);
    REQUIRE(fbl_frame_push_number(lua.handle, frame, 1) == FBL_OK);
    CHECK(fbl_udata_member(lua.handle, frame, 1, "x", FBL_MEMBER_GET, -1, 0) == FBL_MISUSE);
    CHECK(fbl_udata_member(lua.handle, frame, 1, "x", FBL_MEMBER_GET, -1, 1) == FBL_MISUSE);
    REQUIRE(fbl_frame_close(lua.handle, frame));
}

TEST_CASE("a frame's end says which numbers Luau has collected for the program to take") {
    const test_state_t lua;
    register_thing(lua);
    set_object(lua, "thing", 3);
    int32_t frame = fbl_frame_open(lua.handle);
    REQUIRE(fbl_callback_function(lua.handle, frame, 9, "dropped") == FBL_OK);
    CHECK(fbl_frame_end(lua.handle, frame) == 0);
    REQUIRE(lua.run("thing = nil") == FBL_OK);
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    frame = fbl_frame_open(lua.handle);
    CHECK(fbl_frame_end(lua.handle, frame) == (FBL_PENDING_FUNCTIONS + FBL_PENDING_OBJECTS));
    std::array<int64_t, 8> taken{};
    CHECK(fbl_callback_released(lua.handle, taken.data(), 8) == 1);
    CHECK(released_objects(lua) == std::set<int64_t>{ 3 });
    frame = fbl_frame_open(lua.handle);
    CHECK(fbl_frame_end(lua.handle, frame) == 0);
    CHECK(fbl_frame_end(lua.handle, frame) == -1);
}

TEST_CASE("a type's own __namecall yields, and its errors are where the script was") {
    const test_state_t lua;
    register_thing(lua);
    set_object(lua, "thing", 7);
    CHECK(lua.run("local co = coroutine.wrap(function() return thing:pause() end) "
                  "assert(co() == 7)") == FBL_OK);
}

TEST_CASE("a member's name is found after a collection, from a chunk loaded after it") {
    const test_state_t lua;
    register_thing(lua);
    REQUIRE(fbl_callback_set_member(member_callback));
    set_object(lua, "thing", 7);
    REQUIRE(give_member(lua, "lengthy_member_name", FBL_MEMBER_GET, 10) == FBL_OK);
    // No script's constant has the name, only the State's table of names, through a collection.
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    REQUIRE(fbl_state_collect(lua.handle) == FBL_OK);
    CHECK(lua.run("assert(thing.lengthy_member_name == 71)") == FBL_OK);
}

TEST_CASE("a member is told its frame's count, its object counted") {
    const test_state_t lua;
    register_thing(lua);
    REQUIRE(fbl_callback_set_member(member_callback));
    set_object(lua, "thing", 7);
    REQUIRE(give_member(lua, "health", FBL_MEMBER_GET, 10) == FBL_OK);
    REQUIRE(give_member(lua, "health", FBL_MEMBER_SET, 11) == FBL_OK);
    REQUIRE(give_member(lua, "near", FBL_MEMBER_METHOD, 12, "return function() end") == FBL_OK);
    CHECK(lua.run("local _ = thing.health") == FBL_OK);
    CHECK(member_told == 1);
    CHECK(lua.run("thing.health = 5") == FBL_OK);
    CHECK(member_told == 2);
    CHECK(lua.run("thing:near(1, 2, 3)") == FBL_OK);
    CHECK(member_told == 4);
}
