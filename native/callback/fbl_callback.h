#ifndef FBL_CALLBACK_H
#define FBL_CALLBACK_H

// The program's functions in Luau: each is a Luau function that calls the one callback the
// program gives, with its State, a frame of the arguments it was called with, and the number the
// program gave the function. The callback reads the arguments, and leaves the frame holding the
// function's results, giving FBL_OK; or holding only the error to raise, as it is, giving
// FBL_RUNTIME; or holding what to yield, giving FBL_YIELD, which yields the thread that called it,
// when fbl_thread_can_yield says one can, and is an error otherwise. It runs on the State's thread,
// inside a call the program made, so it reaches what the program keeps of the State through that
// thread. A function's number is given back, by fbl_callback_released, once Luau has collected its
// last copy.

#include "core/fbl_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// What a callback gives, besides a status, for its call's results: the frame's last value alone, or
// none, whatever else the frame has, so it needn't take its arguments away first.
#define FBL_ONE_RESULT 100
#define FBL_NO_RESULTS 101

// The callback: the State, the frame of the call, whose slots from 0 are its arguments, the
// function's number, and how many arguments the frame has. A status, as above, or FBL_ONE_RESULT
// or FBL_NO_RESULTS.
// NOLINTNEXTLINE(modernize-use-using): C has no `using`.
typedef int32_t (*fbl_callback_t)(uint64_t state, int32_t frame, int64_t function, int32_t count);

// Sets the callback, the same for every State, and every thread; one that's Null is refused.
FBL_API bool fbl_callback_set(fbl_callback_t callback);

// The callback a registered type's members call, as fbl_udata_member gives them: the State, the
// frame of the call, whose slot 0 is the object's userdata, the member's function, the object's
// number, which the userdata holds, and how many values the frame has. A status, as the
// callback's.
// NOLINTNEXTLINE(modernize-use-using): C has no `using`.
typedef int32_t (*fbl_member_callback_t)(uint64_t state, int32_t frame, int64_t function,
                                         int64_t object, int32_t count);

// Sets the member callback, the same for every State, and every thread; one that's Null is
// refused.
FBL_API bool fbl_callback_set_member(fbl_member_callback_t callback);

// Adds a Luau function to the frame that calls the callback with `function`, as `name` in Luau's
// tracebacks and errors. A status.
FBL_API int32_t fbl_callback_function(uint64_t state, int32_t frame, int64_t function,
                                      const char* name);

// As fbl_callback_function, for a type's __namecall: its frame has the method's name first, as
// `object:name(...)` called it, then the object, then the arguments.
FBL_API int32_t fbl_callback_namecall(uint64_t state, int32_t frame, int64_t function,
                                      const char* name);

// Takes up to `capacity` numbers of functions Luau has collected, into `functions`: how many it
// took, which are taken off what's left to take; -1 for a handle that isn't a State's.
FBL_API int32_t fbl_callback_released(uint64_t state, int64_t* functions, int32_t capacity);

// Adds to the frame where the function the frame's call is from was called, as Luau's errors start
// "chunk:line: ", or "" where that isn't known. A status.
FBL_API int32_t fbl_callback_where(uint64_t state, int32_t frame);

#ifdef __cplusplus
}
#endif

#endif
