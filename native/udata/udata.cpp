#include "core/core.hpp"
#include "fbl.h"
#include "state/state.hpp"

#include <cstddef>
#include <cstring>
#include <exception>
#include <lua.h>
#include <lualib.h>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

// What a program's object is in Luau: a userdata of its number and its type's, and whether its
// making finished, which its last step says, so one whose making failed halfway is nothing to the
// program.
struct object_box_t {
    int64_t object;
    int32_t type;
    bool committed;
};

// An object's userdata's destructor, run as Luau collects it: it keeps the object's number for
// the program to take, in room kept for it, as a destructor mustn't need memory, or touch the VM.
// NOLINTNEXTLINE(misc-const-correctness): Luau's lua_Destructor takes a void*.
void released(lua_State* thread, void* data) {
    auto* state = static_cast<fbl::state_t*>(lua_callbacks(thread)->userdata);
    const auto* box = static_cast<const object_box_t*>(data);
    if (state == nullptr || !box->committed) {
        return;
    }
    fbl::keep_released(state->released_objects, box->object);
    state->live_objects--;
}

// The registry's reference to a registered type's metatable, or LUA_NOREF.
int type_ref(const fbl::state_t& state, int32_t type) {
    if (type < 1 || std::cmp_greater(type, state.type_refs.size())) {
        return LUA_NOREF;
    }
    return state.type_refs[static_cast<size_t>(type - 1)];
}

// What each call names: its State and frame, or null, saying why.
struct found_t {
    fbl::state_t* state = nullptr;
    const fbl::frame_t* frame = nullptr;

    explicit operator bool() const {
        return frame != nullptr;
    }
};

// Whether an object's number is one the weak table, keyed by Luau's numbers, tells apart from every
// other: from -2^53 to 2^53.
bool keyable(int64_t object) noexcept {
    constexpr int64_t most = 9007199254740992;
    return object >= -most && object <= most;
}

found_t find(uint64_t state, int32_t frame) noexcept {
    fbl::state_t* found = fbl::find_state(state);
    return { .state = found, .frame = found == nullptr ? nullptr : fbl::find_frame(*found, frame) };
}

// The State a C function of the shim's runs in.
fbl::state_t& state_of(lua_State* thread) {
    auto* state = static_cast<fbl::state_t*>(lua_callbacks(thread)->userdata);
    if (state == nullptr) {
        luaL_error(thread, "the program's object has no State");
    }
    return *state;
}

// The members of the type of the object at index 1, a userdata of the program's, and the object's
// number into `object`; or null, for what isn't one.
const fbl::type_members_t* members_of(lua_State* thread, const fbl::state_t& state,
                                      int64_t& object) {
    const auto* box =
        static_cast<const object_box_t*>(lua_touserdatatagged(thread, 1, fbl::object_tag));
    if (box == nullptr || box->type < 1 || std::cmp_greater(box->type, state.type_members.size())) {
        return nullptr;
    }
    object = box->object;
    return &state.type_members[static_cast<size_t>(box->type - 1)];
}

// The member of `table` named by the string at `index`, or null, for one it hasn't, or a key that
// isn't a string.
const fbl::member_t* member_named(lua_State* thread, int index,
                                  const std::unordered_map<const char*, fbl::member_t>& table) {
    if (table.empty() || lua_type(thread, index) != LUA_TSTRING) {
        return nullptr;
    }
    const auto found = table.find(lua_tostring(thread, index));
    return found == table.end() ? nullptr : &found->second;
}

// Calls the function in upvalue 1, the type's own for a name that's no member here, with the
// call's values: its results. The program's function is called from here, as Luau called it before
// the shim had members, so where its error was raised is the script's line, and its yield is the
// thread's; another, a Luau function, by lua_call.
int fallen_back(lua_State* thread) {
    int64_t function = 0;
    if (fbl::function_number(thread, lua_upvalueindex(1), function)) {
        return fbl::called_back(thread, state_of(thread), function, nullptr);
    }
    const int arguments = lua_gettop(thread);
    lua_pushvalue(thread, lua_upvalueindex(1));
    lua_insert(thread, 1);
    lua_call(thread, arguments, LUA_MULTRET);
    return lua_gettop(thread);
}

// A registered type's __index: `object.name`, the getter's value, or the method's function, as the
// type's members have them, or what the type's own __index gives.
int member_index(lua_State* thread) {
    fbl::state_t& state = state_of(thread);
    int64_t object = 0;
    const fbl::type_members_t* members = members_of(thread, state, object);
    if (members != nullptr) {
        if (const fbl::member_t* getter = member_named(thread, 2, members->getters)) {
            lua_settop(thread, 1);
            if (getter->function >= 0) {
                return fbl::called_back(thread, state, getter->function, &object);
            }
            lua_getref(thread, getter->ref);
            lua_insert(thread, 1);
            lua_call(thread, 1, 1);
            return 1;
        }
        if (const fbl::member_t* method = member_named(thread, 2, members->methods)) {
            lua_getref(thread, method->ref);
            return 1;
        }
    }
    return fallen_back(thread);
}

// A registered type's __newindex: `object.name = value`, the setter's call, or what the type's own
// __newindex does.
int member_newindex(lua_State* thread) {
    fbl::state_t& state = state_of(thread);
    int64_t object = 0;
    const fbl::type_members_t* members = members_of(thread, state, object);
    if (members != nullptr) {
        if (const fbl::member_t* setter = member_named(thread, 2, members->setters)) {
            lua_settop(thread, 3);
            lua_remove(thread, 2);
            if (setter->function >= 0) {
                fbl::called_back(thread, state, setter->function, &object);
                return 0;
            }
            lua_getref(thread, setter->ref);
            lua_insert(thread, 1);
            lua_call(thread, 2, 0);
            return 0;
        }
    }
    return fallen_back(thread);
}

// A registered type's __namecall: `object:name(...)`, the method's call, or what the type's own
// __namecall gives, which is given the method's name first.
int member_namecall(lua_State* thread) {
    fbl::state_t& state = state_of(thread);
    const char* name = lua_namecallatom(thread, nullptr);
    if (name == nullptr) {
        luaL_error(thread, "a method is called with ':'");
    }
    int64_t object = 0;
    const fbl::type_members_t* members = members_of(thread, state, object);
    if (members != nullptr) {
        const auto found = members->methods.find(name);
        if (found != members->methods.end()) {
            if (found->second.function >= 0) {
                return fbl::called_back(thread, state, found->second.function, &object);
            }
            const int arguments = lua_gettop(thread);
            lua_getref(thread, found->second.ref);
            lua_insert(thread, 1);
            lua_call(thread, arguments, LUA_MULTRET);
            return lua_gettop(thread);
        }
    }
    lua_pushstring(thread, name);
    lua_insert(thread, 1);
    return fallen_back(thread);
}

} // namespace

namespace fbl {

void prepare_objects(lua_State* thread, state_t& state) {
    lua_setuserdatadtor(thread, object_tag, released);
    // The userdata each object has while Luau has it, by its number, which Luau's collector
    // clears as it collects one.
    lua_newtable(thread);
    lua_newtable(thread);
    lua_pushstring(thread, "v");
    lua_setfield(thread, -2, "__mode");
    lua_setmetatable(thread, -2);
    state.objects_ref = lua_ref(thread, -1);
    lua_pop(thread, 1);
}

} // namespace fbl

int32_t fbl_udata_type(uint64_t state, int32_t frame, int32_t type, const char* name,
                       int32_t index_slot, int32_t newindex_slot, int32_t namecall_slot) try {
    const found_t found = find(state, frame);
    if (!found) {
        return FBL_MISUSE;
    }
    if (type < 1 || type > 1000000) {
        return fbl::misuse(fbl::formatted("{} isn't a type's number, from 1", type));
    }
    if (type_ref(*found.state, type) != LUA_NOREF) {
        return fbl::misuse(fbl::formatted("type {} is registered already", type));
    }
    if (name == nullptr) {
        return fbl::misuse("a type needs a name");
    }
    lua_State* thread = found.frame->thread;
    int slots[3] = {};
    int at = 0;
    for (const int32_t slot : { index_slot, newindex_slot, namecall_slot }) {
        const int index = fbl::slot_index(*found.frame, slot);
        if (index == 0) {
            return FBL_MISUSE;
        }
        if (lua_type(thread, index) != LUA_TFUNCTION) {
            return fbl::misuse(fbl::formatted("slot {} isn't a function", slot));
        }
        slots[at++] = index;
    }
    try {
        if (found.state->type_refs.size() < static_cast<size_t>(type)) {
            found.state->type_refs.resize(static_cast<size_t>(type), LUA_NOREF);
        }
    } catch (const std::exception&) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    if (lua_checkstack(thread, 3) == 0) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    for (const int index : slots) {
        lua_pushvalue(thread, index);
    }
    int made = LUA_NOREF;
    try {
        if (found.state->type_members.size() < static_cast<size_t>(type)) {
            found.state->type_members.resize(static_cast<size_t>(type));
        }
    } catch (const std::exception&) {
        lua_pop(thread, 3);
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    auto work = [name, &made](lua_State* stack) {
        lua_createtable(stack, 0, 6);
        lua_pushvalue(stack, 1);
        lua_pushcclosurek(stack, member_index, "__index", 1, nullptr);
        lua_setfield(stack, -2, "__index");
        lua_pushvalue(stack, 2);
        lua_pushcclosurek(stack, member_newindex, "__newindex", 1, nullptr);
        lua_setfield(stack, -2, "__newindex");
        lua_pushvalue(stack, 3);
        lua_pushcclosurek(stack, member_namecall, "__namecall", 1, nullptr);
        lua_setfield(stack, -2, "__namecall");
        lua_pushstring(stack, name);
        lua_setfield(stack, -2, "__type");
        // What getmetatable gives a script, so it never has the table itself.
        lua_pushstring(stack, "The metatable is locked");
        lua_setfield(stack, -2, "__metatable");
        lua_setreadonly(stack, -1, 1);
        made = lua_ref(stack, -1);
        lua_pop(stack, 1);
        return 0;
    };
    const int status = fbl::protect(*found.state, thread, 3, 0, work);
    if (status == fbl::no_room) {
        lua_pop(thread, 3);
    }
    const int32_t settled = fbl::settle(*found.state, thread, status);
    if (settled == FBL_OK) {
        found.state->type_refs[static_cast<size_t>(type - 1)] = made;
    }
    return settled;
} catch (...) {
    return fbl::escaped();
}

int32_t fbl_udata_type_set(uint64_t state, int32_t frame, int32_t type, const char* field,
                           int32_t value_slot) try {
    const found_t found = find(state, frame);
    const int index = found ? fbl::slot_index(*found.frame, value_slot) : 0;
    if (index == 0) {
        return FBL_MISUSE;
    }
    const int ref = type_ref(*found.state, type);
    if (ref == LUA_NOREF) {
        return fbl::misuse(fbl::formatted("type {} isn't registered", type));
    }
    if (field == nullptr) {
        return fbl::misuse("a metatable's field needs a name");
    }
    const std::string_view name(field);
    for (const std::string_view kept :
         { "__index", "__newindex", "__namecall", "__metatable", "__type" }) {
        if (name == kept) {
            return fbl::misuse(fbl::formatted("{} is the type's own", name));
        }
    }
    lua_State* thread = found.frame->thread;
    // Room for the value, and the metatable or the error after.
    if (lua_checkstack(thread, 2) == 0) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    lua_pushvalue(thread, index);
    const fbl::state_t* const setting = found.state;
    auto work = [ref, field, setting](lua_State* stack) {
        lua_getref(stack, ref);
        lua_setreadonly(stack, -1, 0);
        fbl::failure_point(stack, *setting);
        lua_pushvalue(stack, 1);
        lua_setfield(stack, -2, field);
        lua_setreadonly(stack, -1, 1);
        return 0;
    };
    const int status = fbl::protect(*found.state, thread, 1, 0, work);
    if (status == fbl::no_room) {
        lua_pop(thread, 1);
    }
    // Frozen again however the set ended, as a failed one leaves it as it was.
    lua_getref(thread, ref);
    lua_setreadonly(thread, -1, 1);
    lua_pop(thread, 1);
    return fbl::settle(*found.state, thread, status);
} catch (...) {
    return fbl::escaped();
}

int32_t fbl_udata_push(uint64_t state, int32_t frame, int64_t object) try {
    const found_t found = find(state, frame);
    if (!found) {
        return FBL_MISUSE;
    }
    if (!keyable(object)) {
        return fbl::misuse(fbl::formatted("object {} is past what Luau's numbers hold", object));
    }
    lua_State* thread = found.frame->thread;
    // Reading a table raw, by a number, needs no memory.
    if (lua_checkstack(thread, 2) == 0) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    lua_getref(thread, found.state->objects_ref);
    lua_pushnumber(thread, static_cast<double>(object));
    lua_rawget(thread, -2);
    lua_remove(thread, -2);
    if (lua_type(thread, -1) != LUA_TUSERDATA) {
        lua_pop(thread, 1);
        return FBL_OTHER;
    }
    return FBL_OK;
} catch (...) {
    return fbl::escaped();
}

int32_t fbl_udata_new(uint64_t state, int32_t frame, int64_t object, int32_t type) try {
    const found_t found = find(state, frame);
    if (!found) {
        return FBL_MISUSE;
    }
    if (!keyable(object)) {
        return fbl::misuse(fbl::formatted("object {} is past what Luau's numbers hold", object));
    }
    const int ref = type_ref(*found.state, type);
    if (ref == LUA_NOREF) {
        return fbl::misuse(fbl::formatted("type {} isn't registered", type));
    }
    try {
        // Room for its number when it's collected, and for every number not yet taken.
        fbl::make_room(found.state->released_objects, found.state->live_objects);
    } catch (const std::exception&) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    const int objects = found.state->objects_ref;
    const fbl::state_t* const making = found.state;
    auto work = [object, type, ref, objects, making](lua_State* stack) {
        auto* box = static_cast<object_box_t*>(
            lua_newuserdatatagged(stack, sizeof(object_box_t), fbl::object_tag));
        box->object = object;
        box->type = type;
        box->committed = false;
        fbl::failure_point(stack, *making);
        lua_getref(stack, ref);
        lua_setmetatable(stack, -2);
        fbl::failure_point(stack, *making);
        lua_getref(stack, objects);
        lua_pushnumber(stack, static_cast<double>(object));
        lua_pushvalue(stack, -3);
        lua_rawset(stack, -3);
        fbl::failure_point(stack, *making);
        lua_pop(stack, 1);
        // Its last step: nothing after it fails.
        box->committed = true;
        return 1;
    };
    const int32_t status = fbl::run_protected(*found.state, found.frame->thread, 0, 1, work);
    if (status == FBL_OK) {
        found.state->live_objects++;
    }
    return status;
} catch (...) {
    return fbl::escaped();
}

bool fbl_udata_object(uint64_t state, int32_t frame, int32_t slot, int64_t* object,
                      int32_t* type) try {
    const found_t found = find(state, frame);
    const int index = found ? fbl::slot_index(*found.frame, slot) : 0;
    if (index == 0 || object == nullptr || type == nullptr) {
        return false;
    }
    const auto* box = static_cast<const object_box_t*>(
        lua_touserdatatagged(found.frame->thread, index, fbl::object_tag));
    if (box == nullptr) {
        return fbl::fail(fbl::formatted("slot {} isn't one of the program's objects", slot));
    }
    *object = box->object;
    *type = box->type;
    return true;
} catch (...) {
    fbl::escaped();
    return false;
}

int32_t fbl_udata_released(uint64_t state, int64_t* objects, int32_t capacity) try {
    fbl::state_t* found = fbl::find_state(state);
    if (found == nullptr) {
        return -1;
    }
    if (capacity < 0 || (objects == nullptr && capacity > 0)) {
        fbl::fail(fbl::formatted("{} objects can't go there", capacity));
        return -1;
    }
    int32_t taken = 0;
    while (taken < capacity && !found->released_objects.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): C's array of them.
        objects[taken++] = found->released_objects.back();
        found->released_objects.pop_back();
    }
    return taken;
} catch (...) {
    fbl::escaped();
    return -1;
}

int32_t fbl_udata_member(uint64_t state, int32_t frame, int32_t type, const char* name,
                         int32_t kind, int64_t function, int32_t value_slot) try {
    const found_t found = find(state, frame);
    if (!found) {
        return FBL_MISUSE;
    }
    if (type_ref(*found.state, type) == LUA_NOREF ||
        std::cmp_greater(type, found.state->type_members.size())) {
        return fbl::misuse(fbl::formatted("type {} isn't registered", type));
    }
    if (name == nullptr) {
        return fbl::misuse("a member needs a name");
    }
    if (kind < FBL_MEMBER_GET || kind > FBL_MEMBER_METHOD) {
        return fbl::misuse(fbl::formatted("{} isn't a member's kind", kind));
    }
    if (function < -1) {
        return fbl::misuse(fbl::formatted("{} isn't a function's number", function));
    }
    lua_State* thread = found.frame->thread;
    int value = 0;
    if (value_slot != -1) {
        value = fbl::slot_index(*found.frame, value_slot);
        if (value == 0) {
            return FBL_MISUSE;
        }
        if (lua_type(thread, value) != LUA_TFUNCTION) {
            return fbl::misuse(fbl::formatted("slot {} isn't a function", value_slot));
        }
    }
    const bool removing = function == -1 && value == 0;
    if (kind == FBL_MEMBER_METHOD && !removing && value == 0) {
        return fbl::misuse("a method needs the function `object.name` reads");
    }
    fbl::type_members_t& members = found.state->type_members[static_cast<size_t>(type - 1)];
    std::unordered_map<const char*, fbl::member_t>* chosen = &members.methods;
    if (kind == FBL_MEMBER_GET) {
        chosen = &members.getters;
    } else if (kind == FBL_MEMBER_SET) {
        chosen = &members.setters;
    }
    std::unordered_map<const char*, fbl::member_t>& table = *chosen;
    // Room for the value, the names' table, the name, and an error.
    if (lua_checkstack(thread, 4) == 0) {
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    if (value != 0) {
        lua_pushvalue(thread, value);
    }
    // The name, interned and kept in the State's table of names, so its pointer is the name's for
    // as long as the State lives; and a reference to the value.
    const char* key = nullptr;
    int made = LUA_NOREF;
    fbl::state_t* const naming = found.state;
    auto work = [name, value, &key, &made, naming](lua_State* stack) {
        if (naming->member_names_ref == LUA_NOREF) {
            lua_newtable(stack);
            naming->member_names_ref = lua_ref(stack, -1);
            lua_pop(stack, 1);
        }
        lua_getref(stack, naming->member_names_ref);
        lua_pushstring(stack, name);
        key = lua_tostring(stack, -1);
        lua_pushboolean(stack, 1);
        lua_rawset(stack, -3);
        lua_pop(stack, 1);
        fbl::failure_point(stack, *naming);
        if (value != 0) {
            made = lua_ref(stack, 1);
        }
        return 0;
    };
    const int arguments = value != 0 ? 1 : 0;
    const int status = fbl::protect(*found.state, thread, arguments, 0, work);
    if (status == fbl::no_room) {
        lua_pop(thread, arguments);
    }
    const int32_t settled = fbl::settle(*found.state, thread, status);
    if (settled != FBL_OK) {
        return settled;
    }
    try {
        const auto existing = table.find(key);
        if (existing != table.end()) {
            lua_unref(thread, existing->second.ref);
            if (removing) {
                table.erase(existing);
            } else {
                existing->second = { .function = function, .ref = made };
            }
        } else if (!removing) {
            table.emplace(key, fbl::member_t{ .function = function, .ref = made });
        }
    } catch (const std::exception&) {
        lua_unref(thread, made);
        return fbl::record_error(*found.state, FBL_MEMORY, "not enough memory");
    }
    return FBL_OK;
} catch (...) {
    return fbl::escaped();
}
