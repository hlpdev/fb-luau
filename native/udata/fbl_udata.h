#ifndef FBL_UDATA_H
#define FBL_UDATA_H

// The program's objects in Luau: each is a userdata holding a number the program gives it, of a
// type the program registers, whose metatable has the type's __index, __newindex, and
// __namecall, the program's functions, and is locked: a script can't read it, change it, or give
// it to anything else. The same number is the same userdata while Luau has it, and a number is
// given back, by fbl_udata_released, once Luau has collected its userdata, so the program can let
// go of its object.

#include "core/fbl_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Registers type `type`, from 1, named `name`, as typeof() gives it and errors say it. Its
// __index, __newindex, and __namecall are the shim's, which find a member the program's given it
// by fbl_udata_member, by the interned string of its name, and call it; for any other name, they
// call the functions in those slots of the frame, as __index, __newindex, and __namecall are
// called, but for __namecall's, which is given the method's name first, then the object, then the
// arguments. A function of the program's is called as Luau calls it, so its error is raised where
// the script reached the member, and __namecall's can yield, as a method's can; a Luau function's
// can't. A status: one already registered is refused.
FBL_API int32_t fbl_udata_type(uint64_t state, int32_t frame, int32_t type, const char* name,
                               int32_t index_slot, int32_t newindex_slot, int32_t namecall_slot);

// The kinds of a registered type's member: what a script's `object.name` reads, what its
// `object.name = value` sets, and what its `object:name(...)` calls, which `object.name` reads as
// a function, unless the type has a getter of that name.
#define FBL_MEMBER_GET    0
#define FBL_MEMBER_SET    1
#define FBL_MEMBER_METHOD 2

// Gives registered type `type` member `name` of `kind`, in place of any it had of that kind and
// name: the program's function `function`, from 0, which the member callback is called with, with
// a frame of the object's userdata and then a setter's value, or a method's arguments; or, with
// `function` -1, the Luau function in `value_slot`, called with the same. A method's `value_slot`
// is the function `object.name` reads, which a script can call as `object.name(object, ...)`, and
// is wanted. `function` -1 and `value_slot` -1 take the member away. A status.
FBL_API int32_t fbl_udata_member(uint64_t state, int32_t frame, int32_t type, const char* name,
                                 int32_t kind, int64_t function, int32_t value_slot);

// Sets another field of a registered type's metatable, like "__add" or "__tostring", to a slot's
// value. A status: one of the three the type was registered with, or __metatable, is refused.
FBL_API int32_t fbl_udata_type_set(uint64_t state, int32_t frame, int32_t type, const char* field,
                                   int32_t value_slot);

// Adds the userdata of `object` to the frame, if Luau still has it: FBL_OK, or FBL_OTHER,
// adding nothing, when it hasn't, and the program makes a new one. An object's number is from
// -2^53 to 2^53, as Luau's numbers tell those apart; another is misuse.
FBL_API int32_t fbl_udata_push(uint64_t state, int32_t frame, int64_t object);

// Adds a new userdata of `object` to the frame, of a registered type. A status.
FBL_API int32_t fbl_udata_new(uint64_t state, int32_t frame, int64_t object, int32_t type);

// The number of the object a slot's userdata holds, into `object`, and its type, into `type`;
// false for a slot that isn't one of the program's objects.
FBL_API bool fbl_udata_object(uint64_t state, int32_t frame, int32_t slot, int64_t* object,
                              int32_t* type);

// Takes up to `capacity` numbers of objects Luau has collected, into `objects`: how many it
// took; -1 for a handle that isn't a State's.
FBL_API int32_t fbl_udata_released(uint64_t state, int64_t* objects, int32_t capacity);

#ifdef __cplusplus
}
#endif

#endif
