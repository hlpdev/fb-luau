#include "core/core.hpp"
#include "fbl.h"
#include "state/state.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <lua.h>
#include <lualib.h>
#include <string>

namespace {

// The program's callback, which every State's functions call, and the one its objects' members
// call.
std::atomic<fbl_callback_t> the_callback{ nullptr };
std::atomic<fbl_member_callback_t> the_member_callback{ nullptr };

// What a program's function holds: its number, in a userdata Luau collects with the function, and
// whether its making finished, which its last step says, so one whose making failed halfway is
// nothing to the program.
struct function_box_t {
    int64_t function;
    bool committed;
};

// A function's userdata's destructor, run as Luau collects it: it keeps the function's number for
// the program to take, in room kept for it, as a destructor mustn't need memory, or touch the VM.
// A box whose making failed was never counted, and gives nothing back.
// NOLINTNEXTLINE(misc-const-correctness): Luau's lua_Destructor takes a void*.
void released(lua_State* thread, void* data) {
    auto* state = static_cast<fbl::state_t*>(lua_callbacks(thread)->userdata);
    const auto* box = static_cast<const function_box_t*>(data);
    if (state == nullptr || !box->committed) {
        return;
    }
    fbl::keep_released(state->released, box->function);
    state->live_functions--;
}

int call_back(lua_State* thread);
int call_back_named(lua_State* thread);

// Adds a new function of the program's, number `function`, to the frame, as `body` is called: a
// status.
int32_t made_function(uint64_t state, int32_t frame, int64_t function, const char* name,
                      lua_CFunction body) {
    fbl::state_t* found = fbl::find_state(state);
    const fbl::frame_t* in = found == nullptr ? nullptr : fbl::find_frame(*found, frame);
    if (in == nullptr) {
        return FBL_MISUSE;
    }
    if (name == nullptr) {
        return fbl::misuse("a function needs a name");
    }
    const char* kept = nullptr;
    try {
        // Room for its number when it's collected, and for every number not yet taken.
        fbl::make_room(found->released, found->live_functions);
        kept = found->names.emplace(name).first->c_str();
    } catch (const std::exception&) {
        return fbl::record_error(*found, FBL_MEMORY, "not enough memory");
    }
    const fbl::state_t* const making = found;
    auto work = [function, kept, body, making](lua_State* stack) {
        auto* box = static_cast<function_box_t*>(
            lua_newuserdatatagged(stack, sizeof(function_box_t), fbl::function_tag));
        box->function = function;
        box->committed = false;
        fbl::failure_point(stack, *making);
        lua_pushcclosurek(stack, body, kept, 1, nullptr);
        fbl::failure_point(stack, *making);
        // Its last step: nothing after it fails.
        box->committed = true;
        return 1;
    };
    const int32_t status = fbl::run_protected(*found, in->thread, 0, 1, work);
    if (status == FBL_OK) {
        found->live_functions++;
    }
    return status;
}

// What a type's __namecall is: the method's name, which Luau keeps apart from the arguments, goes
// first, then it's what call_back is.
int call_back_named(lua_State* thread) {
    const char* method = lua_namecallatom(thread, nullptr);
    if (method == nullptr) {
        luaL_error(thread, "a method is called with ':'");
    }
    lua_pushstring(thread, method);
    lua_insert(thread, 1);
    return call_back(thread);
}

// What each of the program's functions is in Luau: it calls the callback with its arguments as a
// frame, and gives what's left in it, or raises the error left in it. Luau calls it, so an error
// it raises here, from its own frame, unwinds only through Luau.
int call_back(lua_State* thread) {
    auto* state = static_cast<fbl::state_t*>(lua_callbacks(thread)->userdata);
    const auto* box = static_cast<const function_box_t*>(
        lua_touserdatatagged(thread, lua_upvalueindex(1), fbl::function_tag));
    if (state == nullptr || box == nullptr) {
        luaL_error(thread, "the program's function can't be called: it has no callback");
    }
    return fbl::called_back(thread, *state, box->function, nullptr);
}

} // namespace

namespace fbl {

int called_back(lua_State* thread, state_t& state_ref, int64_t function, const int64_t* object) {
    state_t* const state = &state_ref;
    const fbl_callback_t callback = the_callback.load(std::memory_order_relaxed);
    const fbl_member_callback_t member = the_member_callback.load(std::memory_order_relaxed);
    if (object == nullptr ? callback == nullptr : member == nullptr) {
        luaL_error(thread, "the program's function can't be called: it has no callback");
    }
    state->frames.push_back({ .thread = thread, .base = 0 });
    const auto frame = static_cast<int32_t>(state->frames.size() - 1);
    lua_State* const before = state->current;
    state->current = thread;
    const int32_t count = lua_gettop(thread);
    const int32_t status = object == nullptr
                               ? callback(state->handle, frame, function, count)
                               : member(state->handle, frame, function, *object, count);
    state->current = before;
    // Its frame, and any the program left open on it, which it shouldn't.
    state->frames.resize(std::min(state->frames.size(), static_cast<size_t>(frame)));
    if (status == FBL_OK) {
        return lua_gettop(thread);
    }
    // Its result, on top of what else the frame has, or none: Luau takes a C function's results
    // from the top.
    if (status == FBL_ONE_RESULT) {
        return lua_gettop(thread) > 0 ? 1 : 0;
    }
    if (status == FBL_NO_RESULTS) {
        return 0;
    }
    // What the function left in its frame is what the thread yields, when something can wait.
    if (status == FBL_YIELD) {
        if (thread == state->main || lua_isyieldable(thread) == 0) {
            luaL_error(thread, "%.*s", static_cast<int>(fbl::yield_refused.size()),
                       fbl::yield_refused.data());
        }
        return lua_yield(thread, lua_gettop(thread));
    }
    // Only FBL_RUNTIME leaves the error to raise; any other failure leaves whatever's there, which
    // isn't the script's to see.
    if (status != FBL_RUNTIME) {
        lua_settop(thread, 0);
    }
    if (lua_gettop(thread) == 0) {
        lua_pushliteral(thread, "the program's function failed, and gave no error");
    }
    lua_error(thread);
}

bool function_number(lua_State* thread, int index, int64_t& number) noexcept {
    if (lua_iscfunction(thread, index) == 0 || lua_checkstack(thread, 1) == 0) {
        return false;
    }
    if (lua_getupvalue(thread, index, 1) == nullptr) {
        return false;
    }
    const auto* box =
        static_cast<const function_box_t*>(lua_touserdatatagged(thread, -1, fbl::function_tag));
    lua_pop(thread, 1);
    if (box == nullptr) {
        return false;
    }
    number = box->function;
    return true;
}

void prepare_callbacks(lua_State* thread) noexcept {
    lua_setuserdatadtor(thread, function_tag, released);
}

} // namespace fbl

bool fbl_callback_set(fbl_callback_t callback) try {
    if (callback == nullptr) {
        return fbl::fail("the callback can't be Null");
    }
    the_callback.store(callback);
    return true;
} catch (...) {
    fbl::escaped();
    return false;
}

bool fbl_callback_set_member(fbl_member_callback_t callback) try {
    if (callback == nullptr) {
        return fbl::fail("the member callback can't be Null");
    }
    the_member_callback.store(callback);
    return true;
} catch (...) {
    fbl::escaped();
    return false;
}

int32_t fbl_callback_namecall(uint64_t state, int32_t frame, int64_t function,
                              const char* name) try {
    return made_function(state, frame, function, name, call_back_named);
} catch (...) {
    return fbl::escaped();
}

int32_t fbl_callback_function(uint64_t state, int32_t frame, int64_t function,
                              const char* name) try {
    return made_function(state, frame, function, name, call_back);
} catch (...) {
    return fbl::escaped();
}

int32_t fbl_callback_released(uint64_t state, int64_t* functions, int32_t capacity) try {
    fbl::state_t* found = fbl::find_state(state);
    if (found == nullptr) {
        return -1;
    }
    if (capacity < 0 || (functions == nullptr && capacity > 0)) {
        fbl::fail(fbl::formatted("{} functions can't go there", capacity));
        return -1;
    }
    const auto taken =
        static_cast<int32_t>(std::min(found->released.size(), static_cast<size_t>(capacity)));
    for (int32_t index = 0; index < taken; index++) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): C's array of them.
        functions[index] = found->released.back();
        found->released.pop_back();
    }
    return taken;
} catch (...) {
    fbl::escaped();
    return -1;
}

int32_t fbl_callback_where(uint64_t state, int32_t frame) try {
    fbl::state_t* found = fbl::find_state(state);
    const fbl::frame_t* in = found == nullptr ? nullptr : fbl::find_frame(*found, frame);
    if (in == nullptr) {
        return FBL_MISUSE;
    }
    // Under protection, the work is a C function called from the program's function, which was
    // called from where Luau's code is: 2 levels up.
    auto work = [](lua_State* stack) {
        luaL_where(stack, 2);
        return 1;
    };
    return fbl::run_protected(*found, in->thread, 0, 1, work);
} catch (...) {
    return fbl::escaped();
}
