// Loads the library, makes a State with a time budget, whose watchdog's thread then runs in the
// library, closes it, and lets go of the library: it has to stay loaded, pinned, as unloading it
// would leave the thread in code that's gone. Exits 0 when it's still loaded.

#include "fbl.h"

#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

using new_t = uint64_t (*)(const fbl_state_options_t*, int32_t*);
using close_t = bool (*)(uint64_t);

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): main takes char**.
int main(int count, char** arguments) {
    if (count != 2) {
        std::puts("unload <library>");
        return 2;
    }
#ifdef _WIN32
    HMODULE library = LoadLibraryA(arguments[1]);
    if (library == nullptr) {
        std::puts("the library didn't load");
        return 2;
    }
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): what GetProcAddress gives.
    auto* made = reinterpret_cast<new_t>(GetProcAddress(library, "fbl_state_new"));
    auto* closed = reinterpret_cast<close_t>(GetProcAddress(library, "fbl_state_close"));
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
#else
    void* library = dlopen(arguments[1], RTLD_NOW);
    if (library == nullptr) {
        std::puts("the library didn't load");
        return 2;
    }
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): what dlsym gives.
    auto* made = reinterpret_cast<new_t>(dlsym(library, "fbl_state_new"));
    auto* closed = reinterpret_cast<close_t>(dlsym(library, "fbl_state_close"));
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
#endif
    if (made == nullptr || closed == nullptr) {
        std::puts("the library has no fbl_state_new");
        return 2;
    }
    fbl_state_options_t options{};
    options.time_budget = 20000;
    options.optimization = 1;
    options.libraries = 0xFFF;
    int32_t status = FBL_OTHER;
    const uint64_t state = made(&options, &status);
    if (state == 0 || !closed(state)) {
        std::puts("no State was made");
        return 2;
    }
#ifdef _WIN32
    FreeLibrary(library);
    const bool loaded = GetModuleHandleA(arguments[1]) != nullptr;
#else
    dlclose(library);
    const bool loaded = dlopen(arguments[1], RTLD_NOW | RTLD_NOLOAD) != nullptr;
#endif
    std::puts(loaded ? "the library stays loaded" : "the library was unloaded");
    return loaded ? 0 : 1;
}
