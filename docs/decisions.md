# Decisions

Why the luau package is as docs/plan.md has it, newest last. A decision the user made says so,
with its date; the rest are the lane's, which the user can change.

## Before L0 (2026-11-11)

- **One package, `luau`, over one library, `luau_native`.** Not a set of packages: the type
  checker is in it too (the user, 2026-11-11).
- **Two layers:** a C++ shim whose C API is safe to call with anything, where no Luau error or
  C++ exception gets out, and a typed FutureBlitz API over it, in sol2's style, where Luau's
  stack is never seen (the user, 2026-11-11, with the rest of the design's outline: handles,
  functions both ways, types by reflection, sandboxed by default, the scheduler, and bytecode,
  native code, and the type checker later).
- **Luau 0.746, pinned by its tag**, the latest release when the plan was written (2026-11-07),
  built as C++ with exceptions, Luau's default. `LUAU_EXTERN_C` stays off: it makes the VM's
  errors `longjmp`s, which skip C++ destructors, while the Compiler and Analysis throw C++
  exceptions anyway.
- **A DLL beside the program, not a static archive:** FutureBlitz links programs without a C++
  runtime, and Luau is C++. As fbengine's are, the library carries its runtime inside and
  exports only its `fbl_` functions.
- **Windows builds with MSYS2's UCRT64**, not MINGW64 with `-mcrtdll=ucrt` as fbengine does:
  Luau's Analysis uses `std::stringstream`, and fbengine found iostreams' `mbstate_t` differs
  between a `_UCRT` build and MINGW64's static libstdc++. UCRT64's libstdc++ is built for the
  UCRT. L0 tests it.
- **Luau's flags as the pinned `luau` CLI sets them**, once, before the first State, so scripts
  run as they do under `luau`. Provisional until the user answers plan question 3.
- **Names are prefixed `Luau`**, since `Thread`, `Function`, and `Buffer` are taken and `Import
  luau` brings names in unqualified. Provisional until the user answers plan question 1.
- **Only members marked `@LuauExpose` cross**, since mods are untrusted and reflection goes over
  Private members too. Provisional until the user answers plan question 2.
- **Bytecode is loaded only from a container signed with the program's key**, since Luau's
  loader trusts every byte. Provisional until the user answers plan question 4.
- **Numbers:** FutureBlitz's numbers cross as Luau's numbers, and a value Luau can't hold exactly
  is an error, not a rounded number; `LuauInteger` is Luau's 64-bit integer.
- **The callback path:** C calls one Callback of the package's, which finds its State through a
  ThreadLocal Global by the State's id, since a Callback can't capture and its code is checked as
  work on another thread. L1 proves it on fb 1.3.0 before anything rests on it.
- **The bindings are Package**, made so by tools/bindgen.sh after fb-bindgen, since a program
  mustn't call them and `fb doc --check` would need docs on them otherwise.

## L1 to L3 (2026-11-11)

- **Calls run on a runner thread for each depth, by lua_resume**, not lua_pcall: a failed call
  keeps its frames, which luaL_traceback reads after, and a yield is told apart from an error.
- **Work that can raise runs under one C function the State makes, by lua_pcall**, with copies of
  the frame's values as its arguments and its results left in the caller's frame; what can't
  raise, a push after lua_checkstack, runs bare; and every exported function is a
  function-try-block that catches everything.
- **Arrays don't implement LuauType** (an array type has no Statics); they cross through tables
  and records. Map does.
- **Records are std's Load and Save**, not a For Field loop of the package's own: a record's
  Fields get `T?`, arrays, Maps, Enums, and std's attributes. An empty Luau table is an Array,
  swapped for an Object where Load's error says a Field wanted one.
- **Handles hold their State weakly**, not strongly as the plan first said: a program function
  that holds a handle is held by the State, so a strong handle made a cycle in the most common
  use, a function of the program's calling a Luau function. A handle used after its State is gone
  panics. This changes what the plan, as the user approved it, said of lifetimes.
- **An error crossing into Luau is its Message after where it was called**, as Luau's own errors
  are, since FutureBlitz can't give an Error's Class name as the program runs; it's the Cause of
  the LuauError it comes back out as, matched by its message.
- **No `LuauState` first parameter** for the program's functions: a function captures `[Weak lua]`.
- **`ToFunc` and `ToAction` take their type arguments written**, as overloads by type-argument
  count with no arguments aren't told apart from the type expected.

## L4 (2026-11-11)

- **A Class crosses as itself when it implements `LuauObject`**, an Interface with Static defaults,
  as `LuauRecord` is for data; `Register<T>()` is generated whole by tools/gen_arity.py, as a
  function that calls reflection loops passes their needs on to its callers.
- **What's exposed is Methods, marked:** `@LuauExpose` (gives a value), `@LuauAction` (gives
  nothing), `@LuauGet`, `@LuauSet`. The plan's `@LuauExpose Field` and `@LuauReadOnly` wait for
  FutureBlitz to pick Fields by attribute (gap 10); the two kinds of Method are apart for gap 12.
- **Objects are kept boxed by their type** (gap 11), so one reads back as the type it crossed as.
- **Builder methods are AddMethod, AddGetter, AddSetter, AddOperator**, as Method, Get, Set, and
  Operator are keywords; each takes a `LuauFunction`.
- **Names are strings, not atoms**, in __index and __namecall; atoms wait for a measure that says
  they're needed.

## L5 and L6 (2026-11-11)

- **A buffer's reads and writes past its end panic**, as std's Buffer's do; the numbers are read
  and written in FutureBlitz, little-endian, over byte copies the shim checks.
- **A script is an environment, not a thread:** a table of its own, `_G` itself, reading through a
  frozen and locked metatable to the frozen globals; its chunks load on a thread whose globals it
  is, since Luau resolves globals at load from the loading thread's.
- **print is a Luau function over one of the program's**, made with each State that has the base
  library, writing to `LuauOptions.Print` or std's Print; the plan's script name in front is left
  out, as a call doesn't know its script.
- **No memory count per script:** scripts' code runs on the State's shared runner threads.
- **The time budget is per outermost call**, the interrupt raising past it at every safe point.

## L7 (2026-11-11)

- **A wait is the waiting thread's, as Roblox's is:** `task.wait` and a `SetAsync` function queue
  the thread that called them, which yields to whatever resumed it; `Start`'s loop takes its own
  thread's waits, and the scheduler running the code runs any other's once the program's
  outermost call returns. So a coroutine that waits goes on by the scheduler, as in Roblox.
- **A thread's own `coroutine.yield`, under `Start`, waits for the next tick,** so a script can
  yield a frame; Roblox leaves such a thread suspended, which here would leave `Start`'s Task
  never done.
- **`task.wait` gives the seconds it was asked for**, the scheduler's time, not a clock's count,
  which a program's Scheduler's ticks would make wrong.
- **A thread's errors that nothing waits for go to `LuauOptions.ThreadError`**, by default std's
  `PrintError`, as Roblox prints them; `Start`'s Task throws its own.
- **Closing a State doesn't cut a wait short:** a TaskSource's Task wakes a coroutine on a
  program's Scheduler only after a main tick too (tried), so each driver ends at its wait's end,
  throwing `CLOSED`. A cancelled thread's driver ends quietly, its `Start` Task with no error.
- **A yield the package's own function refuses keeps the kind `YIELD`** out of the call, found by
  its Cause, as other errors raised in a script come out as `RUNTIME`.
- **A thread a call of the program's runs on can't be resumed or closed by anything,** and a
  bare yield on one is `YIELD`; a thread's id is its address, which its references keep alive.
- **The `task` table is frozen**, as Roblox's library tables are read-only.

## L8 (2026-11-11)

- **`Modules` reads files, not modules:** it's given a file's path with its extension, like
  `lib/init.luau` or `lib/.luaurc`, so one function gives both modules and their `.luaurc`s, and
  the shim looks for a module's files as Luau's CLI does. It can throw, and its error is the
  require's. A folder is taken to be there, as nothing asks the program for folders; a path with
  no module is Luau's "no module present at resolved path".
- **A chunk that isn't named `@path` requires from the root,** so `lua.Run(source)` can require
  without a path of its own; Luau's CLI allows only `@` chunks and stdin.
- **A module's globals are its own, as a script's environment is,** so its first load freezes the
  State, as `NewScript` does; its thread runs to its end, as a call's does, so a `task.wait` in
  it is YIELD at once, and a bare yield ends it with YIELD too.
- **A module's error is raised as it was,** its value and message, not wrapped as the CLI's
  "error while running module"; one that gives other than one value is an error saying how many.
- **`.config.luau` isn't supported:** it runs code to configure, which the sandbox doesn't need.
- **An error the shim raises for a yield nothing can wait for is YIELD** out of a call, by its
  message's start, which every such error of the shim's and the package's has.

## The review of L1 to L6, on dev/review-1 (2026-11-11)

The coordinator's decisions, as given in to-luau.md, with what the code made of them:

- **The shim's own function trusts no caller (28):** protect() leaves its work in the State, which
  run_work takes and clears, and raises with none pending. Every other C function of the shim's
  checks its arguments as a script's; a test walks every C function on the stack, and on a thread
  a script kept, during each kind of call, and calls each with nothing, a number, a table, a proxy,
  and an object.
- **getfenv and setfenv are the shim's own (29),** refusing level 0 and C functions; a runner's
  globals are the main thread's at the start of every call. **loadstring loads into its caller's
  environment (30)**, on a thread whose globals are it, marking it unsafe.
- **A collected number always has room (1, 31):** room for every number queued and every live one,
  made at each creation; a destructor finding none asserts in a Debug build. Collect and Step drain
  when no call is open. **A box is committed as its making's last step (32)**, and an uncommitted
  one's destructor does nothing. Luau's own pages hold small objects without asking the allocator,
  so the tests fail a making at points between its steps, besides failing allocations.
- **Every outermost entry from the program has the time budget (12, 33)**, set in protect() and in
  a resume by one guard, which puts depth and the deadline back on every way out (42), saturates
  the deadline (18, 37), and makes a timeout inside protect TIMEOUT. A budget under a microsecond
  is one.
- **Nothing in `frames` is read across protect (40):** the thread's taken by value, by one helper.
- **Records (11, 13, 14, 15, 20):** numbers past an Int64's exact range are Float64s, never a
  panic; Load's error paths are read by a reader of the package's own; a swap covers every element
  of the arrays on the path, so a 10,000-element array of empty records is two Loads; a wanted
  scalar finding an empty table says so; a record's bytes are a Luau buffer; a table is an Array
  only when its keys are 1 to its count.
- **Errors (16, 17, 19, 24, 25):** a LuauError raised in a script by the program's function keeps
  its Kind out of the call, found by its message, the most recent raise winning; another State's
  error value isn't pushed, only its message; a State that fails as it's made is closed; a copied
  value reads through a State of its own once its State is gone.
- **Registration (3 to 8):** a type is kept by an id of its own, as `TypeName` has no module (gap
  17); two marked members of one Luau name, and a marked Method of a shape none exposes, panic at
  Register naming them (gap 16); Close empties each registration; an Add checks its function's
  State and replaces what the type had by that name. **Objects by identity (2) waits on the fb
  lane** (gap 14). A derived type crosses as its base (gap 15).
- **The shim's core (34, 36, 38, 41, 43 to 49):** the error slot holds false and a flag, never nil;
  object numbers past 2^53 are refused; a type's metatable is frozen again whatever happens; with a
  memory limit, the collector's goal is 125 and its step 400, and an outermost MEMORY collects
  everything; the owner's read under the lock; a slot whose 24-bit generations are spent is
  retired; room's reserved before a slot's taken; Close drops frames the program left open; the
  frame functions' catch-alls give -1.
- **Freeze reaches every table the globals' tables hold (35),** not through metatables or
  functions; a table scripts share and write is given by a function or an object.
- **loadstring refuses a source bigger than the memory left (39),** and looks at the budget when a
  compile returns; a compile itself can't be interrupted.
- **Luau stays pinned by its tag (50),** as CLAUDE.md says, and the configure stops when the tag
  isn't commit 12a6ba75 any more.
- **Added (26):** `lua.Step(kilobytes)`, `lua.Has(name)`, `NewScript(name)`, whose name is its
  code's chunk name by default; and `LuauStatesOpen()`, the process's States and their bytes.

## L9 (2026-11-11)

- **The container names its Luau release, not only its bytecode version:** a release can change
  what its bytecode means within one version, so `Load` takes only its own release's.
- **A key is 16 bytes at least,** and a shorter one panics where it's used: a key is a secret, and
  a short one is a mistake, not data.
- **The chunk's name goes in the container,** as the bytecode doesn't carry it, so a traceback
  says the script's path.
- **Compile has no State:** the shim compiles with options it's given, so a build step compiles
  without a VM; a syntax error says the chunk's name as a State's does.

## L10 (2026-11-11)

- **Native code is MARKED by default,** as Luau's own default is, so a game opts its scripts in
  with `--!native`, and `ALL` is an option; `ALL` compiles cold functions too.
- **No userdata types for the compiler yet:** objects share one userdata tag, and the code
  generator's typed lowering keys by tag, so naming the types without a tag each would mislead it.
  A tag per type is a change to the udata area, for later if it's worth it.
- **Native code isn't counted in the memory limit:** the code generator's executable memory is
  its own, outside the VM's allocator; it's about the size of the bytecode it compiles.
- **`lua.NativeFunctions`** is the count of functions compiled, which tests and a game's own
  diagnostics read; there's nothing else to tell native code from interpreted.

## The second review, on dev/review-2 (2026-11-11)

- **A require's path is at most 1,024 bytes of 64 parts (51),** refused at require, before the
  reader's asked; the walk checks the budget each time it reads, keeps only the files it found,
  and lets them go when its module's loaded. A walk is its own, kept aside while the reader runs
  code that requires (58).
- **A part the reader could take for something else is refused (57):** empty, `:`, `\`, NUL, and
  Windows's device names.
- **An exporting module gives a table (52),** or its require's an error; any error after its
  placeholder's made clears the placeholder and its provided flag, so the next require loads it
  anew (53). A module's table is frozen through its fields (55). The modules can't be forgotten
  while one loads (56), and forgetting clears the provided flags too.
- **debug.info and debug.traceback are the shim's (54),** refusing a runner's or a module's thread
  that isn't the caller's, adding one to a level of the caller's own, as the wrap is a frame; a
  runner is reset after every call, which drops a finalizer one script left on it too.
- **getfenv and setfenv, given a function, take one of the caller's own environment (55);**
  loadstring's environment is the nearest Luau function's, and it's refused with none (59).
- **Every MEMORY error collects at the outermost (60),** in record_error, the one place.
- **A resume that fails as it starts ends the thread (61);** with a memory limit, collectgarbage
  can't set the goal, the step, its size, or stop the collector (62).
- **No wait is a timer of its own (64),** as decided, with option (b): a State keeps its waits by
  thread, each with when it's due, and a driver coroutine on a scheduler resumes them at its
  ticks. A thread's Start is a driver, for its thread and what the threads it starts wait for;
  `lua.Start()` is the State's, for the rest. Without one, a wait is a `YIELD` error that says
  so: a State on a worker thread has none, as nothing there can reach Async code (71). The plan
  changed back from "a wait isn't cut short": Close ends every wait at the driver's next wake.
  What replaces it, if the scheduler gets a readable time, is (a): the driver reads the
  scheduler's time at each tick, with no timer at all.
- **A driver's timer waits at most a second, not 50 ms (64), a change from what was approved:** a
  timer made in a tick counts from the tick's end, so at a coarse tick (a test's 0.1 s Step, a
  paused game's long one) a 50 ms cap loses most of each tick and waits run several times late.
  At a second, a wait is late by at most one tick's overshoot each second, and a closed State's
  driver ends within a second of the scheduler's time.
- **At most `LuauOptions.MostWaiting` threads wait (64),** 10,000 by default, past which the
  script's call is an error; a thread waits for one thing at a time, and a second is an error in
  the caller (73).
- **A thread a driver has is WAITING (65):** Resume and Start on it are LuauErrors, not panics,
  as a script can make one wait. A State's driver started twice still panics, as only the
  program does that.
- **One time budget a tick for all a driver resumes (68),** what's still due going first the
  next tick, by `fbl_state_turn`, which opens one deadline over several resumes.
- **A call keeps its most recent 64 errors (69),** the oldest losing only its Cause.
- **A driver is kept by what it holds, not a Defer (70):** its Destroy gives its waits to the
  State's driver, or drops them. A coroutine its Scheduler drops does let go of its frame, so
  that runs, where a Defer doesn't (asked of the fb lane). A thread's id is a number of its own,
  kept by a weak-keyed table in its State, never an address.
- **ThreadError runs once the outermost call ends (74),** so it can close the State, and
  `task.spawn` of a running, dead, or runner thread is an error in its caller.
- **A marked member that can't be exposed is found by its member, not its Luau name (75).** A
  marked Static, ByRef, or Unsafe Method isn't exposed and can't be said, as FutureBlitz's For
  Method doesn't visit them; Register's doc says so, and it's the fb lane's. A marked Method
  with an argument that isn't a LuauType doesn't compile, as Register's Where lines need it, so
  it has no panic case; one of 8 arguments, throwing or not, has.
- **An element type whose FromValue wants an empty Array in some and an Object in others is
  refused (77),** accepted as decided.
- **A copied value's Read still goes through a State made for it (78), against the decision:**
  fb 1.3.0 has no generic `As T` from a Bool or a String, and a Bool isn't an Object to test `Is
  T`, so only `T.FromLuau` makes a T (fbengine-notes/luau/generic_as.fb, for the fb lane).
  AsBool, AsNumber, AsInteger, and AsString read one with none, and Read's doc says so.
- **`LuauStatesOpen(here: True)` counts the calling thread's States:** `fb test` runs tests on a
  pool of threads, so a test that watched the process's count raced the others'; the package's
  own tests count theirs.

## L11 (2026-11-11)

- **The checker asks for nothing across the shim:** a check gives the files it wanted and wasn't
  given, and the package reads them and checks again. The VM's require calls a Luau function as
  its reader; a checker has no State, and a C callback into FutureBlitz would be the shim's first.
  Rounds are as many as the require graph is deep, as Frontend's parse finds every file it can
  reach from what it has before anything's checked.
- **Its diagnostics match luau-analyze's for the same files,** module by module: a corpus
  (tests/check/corpus) keeps what luau-analyze, built from the same Luau, gives
  (tools/analyze_golden.py), and the C++ tests compare. A cycle's modules can come in another
  order, as luau-analyze names them by its root's name and by their full paths.
- **A default limit of 10 seconds a module,** where luau-analyze has none: a game checking mods as
  it loads them mustn't hang on one.
- **Definitions record types where reflection sees them:** Register's loops and SetFunction keep
  each member's and global's FutureBlitz types by TypeName, which Definitions maps to Luau's. A
  record is `any`, as nothing reaches its fields from its name; arguments are `a1`, `a2`, as
  reflection gives no parameter names. What the State sets for itself, `print` and `task`, isn't
  the program's: `task` is declared by hand.

## L12 (2026-11-11)

- **The guide's programs are checked by running them:** tools/guide_programs.py runs every vb
  block of docs/guide.md as a program of its own on the package, as ctest's docs.guide_programs
  does, and each checks what it shows with Expect.
- **The REPL reads its input from stdin, as a REPL does;** ctest gives it a session through a
  CMake script (tests/run_with_input.cmake), as add_test can't give a program input.
- **fb 1.3.0's EmbedFolder leaves out dotfiles,** so examples/modded_game embeds its mods'
  .luaurc as luaurc.json, saying why; a game that reads its mods folder needs none of it. For the
  fb lane: fbengine-notes/luau/embed_dotfiles.fb.

## L13 (2026-11-11)

- **Luau's conformance scripts are copied in** (tests/conformance/scripts), so CI's test job, which
  has no Luau source, runs them. 35 of 59 pass, native code off and on; the rest are listed with
  why. A script's `is_native` is the runner's, which reads Luau's internals; the program's stands
  in from the native-code mode, so the two scripts that ask it of each function run only with
  native code on, as Luau's runner runs them, and native_types, which asks it of a function that
  left native code, is listed.
- **What the conformance scripts found, each fixed with a test:** the shim's debug.info guard
  turned a negative level into 0, so `debug.info(-1)` read the guard's own frame where Luau refuses
  it; loadstring named a chunk "loadstring" where Luau and Lua name it by its source, so its errors
  said `loadstring:1:` where scripts expect `[string "..."]:1:`; and the package had no way to load
  source that isn't UTF-8, which Luau's source can be: `Load` takes bytes now too.
- **UBSan's float-cast-overflow is off for Luau's own code, on for the shim's:** Luau casts a
  double to an int and keeps what the processor gives, a NaN's too (luaH_get, lua_tointegerx, the
  VM's loops), which the sanitizers and the fuzzers found at once.
- **The fuzzers run everywhere ctest does,** over their corpora and random changes of them by
  fuzz/replay.cpp, and for real with libFuzzer, ASan, and UBSan in stability.yml.
- **`LuauProcessMemory`** is new and public: std has no way to read a process's memory or its
  live objects (for the fb lane), which a soak needs. On Windows it's private bytes, as the
  working set jumps by megabytes as Windows trims and grows it.
- **The soak judges memory by thirds,** and only from 5,000 iterations: a heap that grows once
  steps once, where a leak grows at every stretch; a short run's slopes are within its noise.

## L14 (2026-11-11)

- **publish.yml publishes only from a tag the user pushes, or a run the user starts,** and only
  after a dry run of the same archives; its job is in an environment, `publish`, so the
  repository's settings can ask for a reviewer too. The installed check retries `fb add` for up to
  five minutes, as the registry's index can lag the publish.
- **The release's notes are a draft for the user** (fbengine-notes/luau/release-0.1.0.md): the
  tag, the GitHub release, and publishing are the user's to do.
## The third review, on dev/review-3 (2026-11-12)

Written while the PC was kept free for the user: none of it built or run until their go.

- **Bytecode is signed by Ed25519, not an HMAC (79), a change to what was approved (plan question
  4):** the HMAC's key both signs and checks, so the game shipped the key that signs. `Save` takes
  the build's private key and `Load` the game's public key; the signature covers a fixed context
  first; the format is 2. examples/bytecode is two modes, the build's and the game's, the game
  with the public key only.
- **The container's parser reads nothing before checking it's there (83),** and a name with a NUL
  is refused at Compile and Load (84).
- **Native code is off by default, and capped (80):** NativeCode's default is OFF; where on, the
  generator is made with 256 KB blocks and `NativeMemory`'s cap, 16 MB by default, its memory
  counted by its allocation callback and shown as `NativeMemoryUsed`; past it, code runs
  interpreted. L10's "about the size of the bytecode it compiles" was wrong: Luau committed 4 MB
  a State and allowed 256 MB.
- **Native code is used only where it can run (82):** `isNativeExecutionEnabled` after `create`.
- **Five tests unwind through native frames (81),** in ALL and with `--!native`: the budget, an
  error caught and let go, the memory limit, a yield, and a traceback.
- **A task's arguments stay in the State (85):** one table a wait, kept by reference, pushed at the
  resume, counted to the State's limit; nothing of a script's arguments is copied to the program.
- **A chunk's name, loadstring's too, reaches nothing above the root (86):** a chunk of any name
  but a path's requires from the root, as a module "=" there; a path's name goes through the
  parts and length checks, as require's argument does; the .luaurc search keeps to the budget.
  The decision had loadstring mark a script's "@" name "=", so its chunk never named where
  require looks; that changes how Luau shortens a long name in errors, which Luau's conformance
  checks (errors.luau), and the checks are what keep a script within the root, so the name stays
  as given. A script that names a chunk for a module's path requires from there, which reaches
  only what the program gives every script.
- **The waits' driver reads its scheduler's time (87),** fb 1.3.2's `Scheduler.Current.Time()`: no
  timer coroutine, no quantum, no 1 s cap. A wait made in the driver's turn counts from the time
  then; one made outside it, in a call of the program's or a thread's first resume, from the
  driver's next turn, on its own scheduler. So a wait is never early, and at most a tick late.
  A thread's Start, ending, gives what it still drives to the State's driver, or, with none,
  ends each as a YIELD error to ThreadError.
- **A driver checks its State after every resume and Report (88),** and gives CLOSED once
  ThreadError closed it, not a panic.
- **The tick's budget decides only whether another thread starts (89):** each resume has the
  State's budget of its own, so a hog ends only itself; `fbl_state_turn`'s shared deadline isn't
  used by the driver now.
- **A tick inside a call of the program's is no turn (94):** `fbl_state_turn`'s 3 says whether a
  call runs, and what's due goes the next tick.
- **A level's function of another environment is refused (90),** by getfenv, setfenv, and
  debug.info's "f", as a function given one is.
- **Freezing follows metatables (91);** what a module's functions reach by upvalues stays its own,
  and the docs say so.
- **An Async function's wait is checked before the program's function is called (92).**
- **lua.Start() runs until the State closes (93):** said in its doc, the guide, the READMEs, and the
  plan; a program closes the State to end it.
- **A require's placeholder is cleared and frozen on every way out (95),** by a catch that clears
  and rethrows, and the load fills a cyclic requirer's placeholder itself, where a failure clears
  it, rather than leave Luau's require to, where one partway would leave it writable.
- **Kept errors are capped by a megabyte of text too (96).**
- **A require's path counts backslashes as separators (97).**
- **A wait entry belongs to its wait (98):** a thread's own wait keeps the function it waits in
  (fbl_thread_waits_in), and is dropped at its turn when the thread isn't suspended in it, as when
  a script resumed or closed it; a thread that waits again while its old entry is kept replaces
  it.
- **The two tests (99) can't stand as they were:** the wrong-self test took a type's handler from
  the stack of the thread that called the Method, and the Method's call back into Luau runs on a
  runner of its own, whose levels don't reach that thread, and review-2 refused another call's
  thread to debug.info: the handler is on no stack a script can read, which is the fix. For the
  same reason escape_test's walker stays at `found >= 1`. 54's finalizer test now fails without
  its fix, a failing call resetting the runner. 61 has no test yet: it wants 200 nested C calls
  ending in a program function that resumes.
- **Objects by identity (2) still waits on fb:** fb 1.3.1's `Identity<T>` needs `T: Class`, and
  LuauObject's Static defaults, an Interface's, can't say Self is one, convert their value to an
  Object, or key by `Identity<Object>` (fbengine-notes/luau/interface_identity.fb, for the fb
  lane). Written with `T: LuauObject & Class`, it didn't compile there; it's backed out, and the
  Map is by the Class's own `==` and Hash meanwhile.
- **Only the driver reads its scheduler's time:** `Scheduler.Current` is the main thread's, and a
  State on a worker thread would reach it through a wait's call, so a wait made in a turn is due
  from the turn's time plus the real time the turn's taken since, which is exact on the main
  scheduler and late by that much on a hand-ticked one.
- **fb 1.3.2,** in project.toml and every workflow. The workarounds fb 1.3.1's fixes made needless
  are out: the Throws Error lambda, the Dog that couldn't list LuauObject, the drivers' array
  instead of a Map of Weak, and the compile test, now a run that Register's panic names.
  `@LuauAction` stays, as it says what a Method is.

## The fourth review, on dev/review-4 (2026-11-12)

- **A level given as a numeric string is checked as its integer (100),** as Luau takes one.
- **Any thread's levels go through the environment check, and a thread belongs to its main
  function's environment (101):** coroutine.resume, close, and a wrapped coroutine's call, and
  task.spawn, defer, delay, and cancel given a thread, refuse another script's; its status is
  anyone's to read. The coroutine library's resume, close, and wrap are the shim's, over Luau's.
  With no scripts of their own, every thread's environment is the shared one, and nothing
  changes.
- **The bytecode example's game has its public key compiled in (102),** `Embed("game.pub")`, and
  the build is given its private key from outside what it writes; keys/build.key is the
  example's own, which a real game's never is. A key of the wrong length stays a panic.
- **A turn resumes the entry it collected (103),** by RefEquals, never a newer wait of the same
  thread's.
- **A stale wait of a thread's own is dropped wherever a wait is checked (104),** in CanWait, so an
  Async program function a thread calls after a script went around its wait isn't "waits
  already".
- **A turn's clock starts where its time is read (105);** the plan says a wait made outside a turn
  is at most two ticks late.
- **A driver destroyed with no heir gives its waits to ThreadError (106),** as HandedOver does.
- **The tests (107):** the hog's bystanders spin 10 ms each, so one is resumed with the tick's
  budget nearly spent, which a shared deadline would end; 98's second half asserts `done`.
- **A native stack guard, found on the way:** writing 61's test, string.gsub's callbacks nested in
  each other ended the test process with a stack overflow, 0xC00000FD, at about 135 levels on
  Windows's 1 MB main thread, Release too, short of Luau's 200 C calls: any script could end a
  game. The shim's interrupt, which every Luau call reaches, now raises a stack overflow error
  128 KB short of the thread's stack's end, which each thread asks its platform for once
  (VirtualQuery's reservation, pthread_getattr_np, pthread_get_stackaddr_np); where it can't,
  past 384 KB from the call's outermost entry. A fixed 384 KB from the entry, tried first, stopped
  Luau's own pm.luau, 60 nested gsubs, at about 50. On a thread with a small stack, a script nests
  less: the thread's stack is the limit, not Luau's 200 C calls. It also makes 61's failure, a
  resume refused at Luau's 200 C calls, unreachable from a script where the stack is small, so
  61's test is this one's.
- **An Async program function's String argument is a copy (108),** noted in the guide, with
  LuauValue or LuauTable for large ones.
- **Checking runs a mod's type functions under two limits (109):** Luau 0.746 always parses
  `type function`, and its solver runs the body in a VM whose heap had no limit. LuauChecker
  takes `typeFunctionMemory`, 64 MB by default, Luau's DebugLuauTypeFunctionRuntimeHeapLimit,
  which is the process's: the smallest any checker asks for is every checker's, lowered only
  while no check runs (a shared lock each check holds). A time limit of 0, "as long as it
  takes", is refused, so a loop in a type function always ends. The C API's fbl_check_new takes
  the heap limit.
- **The modded game survives each bad mod (110):** its check and load are caught for it alone,
  as a LuauError, and a mod that fails is dropped with the tick hooks it gave; four more mods
  show it, one for each way a mod failed to load before (a MEMORY error, a loop with its
  checking off, an error after hooking the tick, and two init files), which ctest's regular
  expression expects, beside the good ones playing.
- **Sandboxed by default, as the approved plan said (112):** LuauOptions' MemoryLimit is 256 MB
  and TimeBudget 10 seconds unless the program sets them, 0 being none by its own choice, so a
  runaway script can't take a program with it unasked; the rest of the sandbox was already the
  default. `LuauOptions.Sandbox()` is the mods' preset: 64 MB, 50 ms, 1,000 waits, and the
  defaults' libraries, collectgarbage, loadstring, getfenv, and native code said again, so a
  mod keeps them whatever the defaults become. Every library stays, each being safe for a
  script of its own. The modded game starts from it; the conformance runner sets no limits, as
  Luau's has none.
- **The guide says what a pcall catches and whose memory it is (113):** a script's pcall catches
  "not enough memory", as Luau's does, but not a timeout; the memory limit is the State's, so a
  hoarding mod fails the others' calls, and a State for each mod is how to give each its own.
- **An object of a Class with its own `==` is documented (114),** in the guide and objects.fb,
  until 1.3.3 lets finding 2 be fixed.
- **Compiling ahead sets Luau's flags (117),** as every entry that reaches Luau does, so bytes
  compiled before any State are a State's, and a compile on one thread doesn't race the first
  State on another. The bytecode tests' first case compares bytes from before a State with
  bytes from after.
- **An exception at the shim's edge is counted (118),** `fbl_core_escaped`, the process's: every
  fuzzer fails when it moves in an input, and every C++ test's State checks it's 0 as it closes,
  so the shim's first rule is a finding though the export gives a status the API has. The new
  fuzz targets and the exports not yet fuzzed are 0.1.1's.

## The fifth review, on dev/review-5 (2026-11-12)

- **The thread fence of 101 is out whole (123):** coroutine.resume, close, wrap, and finally, and
  task.spawn, defer, delay, and cancel are Luau's and the package's own again, with no check of
  whose thread it is. It refused ordinary module code (require gives each module an environment
  of its own, so a module's generator, a helper resuming what it's given, and a Signal's Wait),
  it was bypassed wherever the guarded function had no Luau caller, and the wrapped call popped
  one value too many with no caller. What stays: debug.info's levels and thread argument checked
  by environment, and runners refused. A thread a script hands to another's code is theirs to
  resume or close, as a function it hands over is theirs to call; mods that mustn't touch each
  other get a State each (125). fbl_thread_is_callers is gone.
- **A check that reaches a `type function` is refused (124),** a "TypeFunction" diagnostic at
  each, found in the parse before the solver, so none is run: a type function's print, types.*,
  and nested calls ran in the host's strings, arena, and native stack, which no limit held. The
  heap limit of 109 stays as a second fence.
- **An own level of INT_MAX isn't shifted (128),** which would overflow; Luau refuses it.
- **A State a mod (125):** in one State a mod's memory, waits, threads, and required modules are
  every mod's, so one that hoards to just under the limit, or holds every wait, fails the
  others, and a dropped mod's threads run on. The modded game gives each mod a State of its own,
  made with Sandbox(), closed when the mod's dropped; the guide says a State is what keeps one
  mod from another, scripts in one State being one author's files. The checker's definitions
  come from a State given the API the same way, closed after.
- **LuauState() is LuauState(LuauOptions()) (126):** its tick budget and waits limit are the
  defaults', 10 seconds and 10,000, where the tick budget was none.
- **The bytecode example makes its key pair (127):** examples/bytecode/keygen makes an Ed25519
  pair once, where there's none, keys/build.key and game.pub, both ignored by git; ctest runs it
  first. The pair committed before is out of the tree, though in the history, which only a
  force-push would take out; it was only ever the example's. `*.key` and `*.pub` are binary.
- **The stack guard's own test (128):** tests/state runs 190 nested gsubs on a thread with 512 KB
  of stack reserved (CreateThread's reservation on Windows, where winpthreads' stack size is
  only the first commit; pthread's elsewhere) and expects the guard's message, so it can't pass
  on Luau's own C call limit. is_callers_thread went with 123.
- **Finding 2, on fb 1.3.3:** an object's userdata is found by `Identity<Object>`, the object
  converted by `As? Object`, which 1.3.3 allows of an Interface-constrained type parameter's
  value: two objects a Class calls equal each have their own, and one whose Hash changes keeps
  its one. fb 1.3.3 in project.toml, every workflow, and the READMEs; the plan's gap 14 is fixed.

## The sixth review, CI on dev/review-4 (2026-11-12)

- **The shim links pthreads wherever it's linked (129):** the stack guard's pthread_getattr_np
  and pthread_attr_getstack are in libpthread before glibc 2.34, so Threads::Threads is on the
  shim's objects, which the library, its tests, and the fuzzers all link.
- **No test's result depends on the machine's speed (130, 132):** a memory test takes its memory
  in one step, one string.rep past the limit; a volume test has no time budget; the tick's
  budget is tested by counting what a tick starts (at most six 4 ms resumes in 20 ms); the hog
  test's margins are half its budget, and a wall-clock bound goes through luau/tests/support's
  Slack, four times on GitHub's runners. The modded game's hoarder takes its memory in one step.
- **The guard's "fine" depth is twenty (131):** fb test runs on threads of 512 KB on macOS,
  where the guard stops about fifty levels of nested gsubs, fewer in a debug build, as it
  should; the guard's own test is in tests/state.
- **The guard's own test runs on 256 KB (133):** 512 KB held 190 of a Release build's levels on
  Linux, about 2 KB each, so nothing stopped them. On 256 KB the guard leaves 128 KB, which 190
  levels pass in any build whose level takes over 700 bytes, short of Luau's 200 C calls.

## The seventh review, publish.yml on dev/l14-release (2026-11-12)

- **Publishing is by hand only (134),** on the tag v<version> of luau/project.toml, which a
  `version` job checks before anything else runs, as fbengine's does: a pushed tag publishes
  nothing, as a published version can't be taken back.
- **A first version publishes by token (135):** the registry answers a package it doesn't have
  with 403, so the Publish step's env has FB_REGISTRY_TOKEN from the secret of that name, which
  fb uses when it's set, and trusted publishing when it isn't.
- **The release is posted to Discord (136),** as fbengine's: the GitHub release's first
  paragraph, made before the run with the notes the user approves, pinging
  DISCORD_RELEASES_ROLE, only for futureblitz.dev, and with nothing posted and nothing failed when
  DISCORD_RELEASES_WEBHOOK or the role isn't set.
- **The registry is a choice of two (137):** `futureblitz`, futureblitz.dev, the default, or
  `staging`, https://staging-index.futureblitz.dev/, as fbengine's. The input was
  `futureblitz.dev`, which `fb publish --registry` would have taken for a folder, as fb names
  futureblitz.dev's registry `futureblitz`; the installed check adds from staging by a
  [registries] entry, as fbengine's does.


## 0.1.1, the findings left from the reviews (2026-11-12)

- **One deadline for a check (115):** Luau gives each module its own time limit, so a check of N
  modules took N times it. A check now has the checker's limit for all its modules, across the
  runs it takes the program to give its files: a thread of the shim's cancels Luau's token at the
  deadline, which the solver asks between constraints, and no module's begun after it. Luau's
  constraint generation, which runs before a module's solver, and its lint can't be stopped, and
  Luau begins together the modules that need none of the others, so a check can run past the
  limit by those of the modules under way; the header, the docs, and the plan say so. A check
  past it gives one TimeLimit diagnostic, at the module checked, and none of its modules' others,
  as Luau gives no results for a cancelled check.
- **No Discord post:** by the user's word, luau isn't an official library, so publish.yml's
  `discord` job (136) is taken out, and nothing presents the package as official.
- **LuauCheckerOptions.Enforced (116):** a struct of the checker's options, Mode, TimeLimit,
  TypeFunctionMemory, and Enforced, for a LuauChecker made from it, beside the New of 0.1.0,
  which stays. With Enforced, the checker's mode and Luau's default lint hold for every module:
  its `--!strict`, `--!nonstrict`, `--!nocheck`, and `--!nolint` lines are taken out after the
  parse, its mode set, and a `.luaurc` gives only its aliases. It's off by default, as
  luau-analyze has it, for editor support and tooling; the modded game turns it on, and the guide
  says the checker is a help to a mod's author and the sandbox is what holds a mod. In the C API
  it's fbl_check_enforce, a new export, so fbl_check_new is as it was.
- **The type functions' heap lock is warmed before its first use:** MinGW's winpthreads sets a
  std::shared_mutex's lock up on its first use, and threads that first use it at once can fail
  (a lock_shared that gives EINVAL: a debug build asserts, a release build goes on unlocked and
  later unlocks what it never held). It showed as an assertion in `fb test luau` when the checker's
  tests first ran together. The lock is now made by a function's static, which locks and unlocks
  it once, alone; it's the only shared_mutex in the shim and Luau, and std::mutex has no such race.
- **The fuzzers reach every export (118):** the API fuzzer calls each of the 104, with a callback
  whose function's number picks the status it gives, valid or not; a new fuzzer, `mod`, runs the
  input as a mod does, in a frozen State's script environment with the program's functions that
  call back in, raise, and yield, a registered type, and require over a module the input gives;
  the checker's fuzzer gives definitions, and is enforced and forgets for some inputs. stability.yml
  runs `mod` as it does the others.
- **A State closes with a driver's turn left open:** fbl_state_close refused a State whose
  program began a turn and didn't end it, as a turn counts as a call, so the State never closed;
  the API fuzzer found it. Nothing runs in a turn the program holds open, so close now ends it;
  a call running, or a function of the program's that Luau called, still refuses the close.
- **The soak keeps a State and a checker for its run (119):** beside the State it makes and
  closes each iteration, it keeps one, as a game keeps a mod's, frozen by its first require, and
  does the same work in a script of its own there, its modules required and forgotten; and one
  checker, which forgets and checks two modules each iteration. It judges the kept State's own
  memory, collected whole at each sample, at 8 bytes an iteration, beside the process's at 64.
  ctest's run is judged by its exit code, which a failed iteration sets, not by a line it prints.
- **The package's tests under ASan and UBSan (120):** stability.yml's `package-sanitized` job
  builds the library alone with them, by GCC, whose runtimes are shared, builds `fb test luau`'s
  program with `fb test -o`, and runs it with the runtimes preloaded, as fb's program isn't built
  with them, and LeakSanitizer on. GCC rather than the C++ tests' Clang, as Clang's runtime for a
  shared library is one more thing to preload; run in WSL's Ubuntu with GCC 15 before it landed,
  all 202 tests passed. Windows has none, as MinGW's GCC has no sanitizers; the plan says so.
- **Stand-ins and cuts for the conformance scripts (121):** pcall.luau, tables.luau,
  coroutine.luau, and iter.luau ran no case for want of one of Luau's runner's helpers each. Now
  makelud is an object of the program's, one for each value; cxxthrow, a program function that
  throws "oops"; cYieldingIterator, a Luau function that yields and continues; and pcall.luau has
  12 MB, as the runner refuses any allocation past 8 MB and the script counts on it. What only
  the runner can do is cut, from a case's first text to the text after it, each with why:
  coroutine.luau's `assert(main == nil)`, pcall.luau's resumeerror, and tables.luau's cases of
  setallocationlimit. 76 runs pass, 20 scripts skipped, from 24.
- **122's small items:** Definitions declares `nil` each of Luau's globals the State's options
  turned off, loadstring, getfenv and setfenv, collectgarbage, the base library's, and each
  library left out, which Luau's own definitions still declare, so the checker refuses what the
  State would at run time (a library's string methods, which come by the string metatable, it
  can't). A getter and a setter of two types are declared `read` and `write` each. Two
  registered types of one name, from two modules, which are each their own at run time (an
  earlier decision, with its test), but one to typeof and the checker, are declared as one type
  with the members of each, where Definitions showed only the last's. Columns are said to count UTF-8
  bytes, and the plan's AddDefinitions has its Try.
- **61 has its test:** a resume from an error handler past Luau's 200 C calls fails before the
  thread runs, and the thread is ended, as the header says, not left suspended; without the
  fix the test fails.
- **Checkers take turns (138):** ThreadSanitizer found Luau's Analysis writing a static counter,
  each Error type's number, with no lock, as two checkers were made on two threads; Luau makes an
  Error type wherever its solver needs one, so two checks at once race there too, whatever the
  shim locks around making one. So Analysis is taken as not safe on two threads at all: one lock,
  the process's, recursive, is held by everything of a checker's that reaches it, making one, a
  check, definitions, enforcing, forgetting, and freeing one, which is done by the checker's
  deleter wherever its last holder lets it go. The type functions' heap limit, which had a lock of
  its own, is set under it. Checks on two threads run one after the other, and LuauChecker's docs
  say so; giving files and reading diagnostics don't wait. A check's time limit starts once it
  holds the lock, so waiting its turn isn't counted against it. Two tests run under TSan: two
  threads checking two modules at once for 1.5 seconds, and a check beside a State's scripts on
  another thread.
- **Luau's bit32 shifts by -2147483648 aren't checked by UBSan (139):** the bytecode fuzzer found
  Luau 0.746's b_rshift (VM/src/lbitlib.cpp:99) negating a count of INT_MIN; b_shift negates it
  again (:73) and, unoptimized, shifts by what's still negative (:78), which a Debug build under
  GCC showed once the first was off. Compilers wrap the one and the processor takes the other
  modulo 32, so a script gets a number, but both are undefined. Luau's source isn't patched: the
  sanitizers' builds leave signed-integer-overflow and shift unchecked for lbitlib.cpp alone,
  beside float-cast-overflow (cmake/luau.cmake). Shift's whole group, not shift-exponent alone,
  as GCC 15 kept checking the exponent with only that off; that's one more than the coordinator
  decided, for the same input on the same path. A C++ test and a package test shift by
  -2147483648 and 2147483647 with rshift, lshift, and arshift, and the crash input is in the
  bytecode fuzzer's corpus. Telling Luau's maintainers is the user's to decide.

## 0.1.2, finding 140 from the game (2026-11-13)

- **A `T?` isn't a LuauType yet (140):** the game wanted a marked Method to give an item or nil.
  The coordinator decided `T?` is a LuauType wherever T is one, but FutureBlitz 1.3.3 and 1.3.4
  refuse an Extend of a `T?`, generic or of one type, so it can't implement LuauType's Statics,
  and nothing in the package works around it; the program that shows it went to the fb lane
  (fbengine-notes/luau/extend_nullable.fb). Definitions already writes a type name ending in `?`
  as Luau's `T?`, so it says so once one can cross.
- **`LuauValue.Nil(lua)` and `LuauValue.Of(lua, value)` (140):** meanwhile a program makes a
  LuauValue of its own: Nil a nil of the State's, and Of any LuauType's value as Luau would have
  it, through a frame of its own, so a value Luau keeps, a table or an object, is kept in that
  State. A function of the program's that gives an item or nil gives a LuauValue, which
  Definitions declares `any`. Of needs the State, so an object the State keeps that makes one
  holds its State weakly, as the package's handles do, or the two keep each other.
- **Register doesn't take the `?` off a marked Method's `T?` either (140):** the coordinator asked
  whether the bindings could, with no Interface on `T?`. A typed For Method loop over
  `Func(): R?` does bind R to the T, but the loop beside it over `Func(): R`, which each shape
  has, takes the same Method with R a `T?`, and its `Where R: LuauType` is a constraint each
  Method meets, not a line that picks, so Register fails for any type with one; nothing says "not
  a `T?`". And arguments would need a loop for each mix of T and `T?`, 2^n a shape. So it isn't
  done; the program went to the fb lane (fbengine-notes/luau/loop_nullable_result.fb).

## 0.1.2, finding 141 from the nightly stability run (2026-11-13)

- **Luau's libraries that overflow a script's ints are built with -fwrapv (141):** the load
  fuzzer found Luau 0.746's os_time taking 1 from a script's month of -2147483648
  (VM/src/loslib.cpp:193). The coordinator decided what a script gets is to be defined in what
  ships, not only quiet under the sanitizer, so loslib.cpp is built with `-fwrapv` in every
  build, and 139's lbitlib.cpp too, in place of its `-fno-sanitize=signed-integer-overflow`; its
  `-fno-sanitize=shift` stays, as a shift by a count still out of range isn't defined by
  `-fwrapv`. Both GCC 15 and Clang 19, CI's, report no signed overflow under `-fwrapv`, checked
  with a small program in WSL, so no `-fno-sanitize` is wanted for it. A read of the libraries
  a sandboxed script calls found the same kind in ltablib.cpp (table.concat's first index less 1,
  :307; table.find's next index, :645), lbuflib.cpp (buffer.copy's and fill's default sizes,
  computed even when a size is given, :257, :278), lutf8lib.cpp (utf8.codes' iterator, :244),
  lbaselib.cpp (ipairs' iterator, :241), more of lbitlib.cpp (:73, :107, :137, :152), and more of
  loslib.cpp (os_timegm, :37 to :40; os_date's year, :142); each file is built the same way. The
  same in ltable.cpp's luaH_rawfind (:419), which table.find calls in place of its own loop with
  Luau's LuauTableFindImprovement, one of the flags the shim turns on, so ltable.cpp, the VM's
  tables, is built with `-fwrapv` too; it costs the compiler only the int loops it could widen
  assuming no overflow.
  Read and found sound: lintlib, lstrlib, the rest of ltablib, lutf8lib, and lbuflib, lmathlib,
  the rest of lbaselib, lcorolib, lveclib, and os.difftime. A C++ test and a package test call
  os.time with each field at both ends of an int and os.date at a year past an int's, and
  another pair calls each of the others, each twice for the same answer; the crash input is in
  the load fuzzer's corpus. Telling Luau's maintainers is the user's to decide, as with 139.

## 0.2.0, the game's rework, L10: writable modules (2026-11-27)

- SCP:CBX's rework makes every piece of the game a Luau script, and the agreed way for one mod
  to change another's piece is to require its class and put a function of its own in it, which a
  frozen module refuses. Freezing stays the default, the right trade for most programs, and
  `LuauOptions.WritableModules` (the library's `writable_modules`, in the options' spare byte)
  leaves a module's table as its script made it. The program's globals stay frozen either way,
  from the first NewScript or require on, so the kit's libraries are still no mod's to replace.
- A module required in a cycle is the placeholder Luau's require gave the cyclic requirer,
  filled by the shim. Luau's require would fill it again after load, and freeze it, so the shim
  now clears the placeholder's "provided" mark as it fills it: Luau caches the filled one as the
  module's value and leaves it as the shim did, frozen or not. A test fails without that.
- What the lane also saw, "a chunk can't set a global in a State given Modules", is the design:
  code run on the State itself sets the State's globals, which freeze at the first NewScript or
  require; a script's own globals are writable. The guide now says so, and why Luau's fast paths
  for built-ins are a script's and not code's run on an unfrozen State.

## 0.2.0, the game's rework, L2: the time budget's watchdog (2026-11-27)

- The rework measured a State's time budget at about 20 ns at every safe point, a turn of an
  empty loop 23 ns with one and 3.2 ns without: the interrupt read the steady clock each time. A
  game's mods must have a budget, so that was on everything a script does.
- Of the ways to take it out, reading the clock every Nth safe point would cost little, but a
  hostile script runs N of its slowest C calls past the deadline, unseen. So the shim does as Luau
  means its interrupt to be used: one watchdog thread of the process's, started with the first
  State that has a budget, waits for the soonest deadline of every State's running call, and
  marks that State's watch once it's past; the interrupt compares the mark with the deadline it
  armed, a relaxed load, and reads the clock only when they match, which then raises as before.
  A State arms its watch with a store and wakes the watchdog only when its deadline is sooner than
  what the watchdog waits for, once in a budget's time; the watchdog says what it waits for and
  then reads the watches again, so no deadline's missed between the two. The watches are weak, so
  a State that closes is let go of at the next look; the watchdog itself is never destroyed, as
  its thread waits through the process's end.
- The watchdog's thread runs at Windows' time-critical priority, and elsewhere at SCHED_FIFO's
  most when the system lets it (the review's finding 3): with every core of 32 busy, a 20 ms
  budget ran 41 ms at worst with it, 45 without.
- Windows' timed waits, a condition variable's too, end at the system timer's 15.6 ms ticks: a
  runaway script with a 20 ms budget ran 31 ms. There the watchdog waits on a high-resolution
  waitable timer (Windows 10 1803 on, a plain one before) and an event a State sets, and a runaway
  script with a 1, 20, or 50 ms budget stops within 0.7 ms of it.
- Measured (tests/bench, release, the user's PC): a turn of an empty loop 2.6 ns with a 10 s
  budget and 2.5 ns without; of a while loop 7.8 ns both; of a loop calling the script's own
  function 11.5 ns and 11.4 ns. Before, 24.4, 25.6, and 74.6 ns with the budget.
- Found on the way: a driver's turn added the budget to the clock with no bound, so a budget past
  what the clock holds overflowed, and the turn was spent as it began. Both now arm the deadline
  the same way, bounded. A test fails without it.

## 0.2.0, the game's rework, L1: members by the shim, and a call's State found with no lock (2026-11-27)

- The rework measured a script's reach of a registered object's member at 320 to 450 ns, and a
  plain function of the program's at 59: `__index` was the program's one function, which made a
  String of the key, found the member in a Map by it, asked the library for the userdata's
  number, found the object in a third Map, and pushed, five calls into the library on the way.
- Now the shim has a type's members: `fbl_udata_member` gives one, a getter, setter, or method,
  by its name, as the program's function's number, which a second callback, the member
  callback, is called with, along with the object's number; or as a Luau function, for one
  added by hand. The shim keeps them by the pointer of the name's interned Luau string, which a
  table of the State's keeps alive, so the same name is the same pointer, and a script's key is
  found by its own. The type's metatable has the shim's `__index`, `__newindex`, and
  `__namecall`, and the program's three are what a name that's no member goes to, which says
  there's none, as before; the program's `__namecall` is now given the method's name first.
  The package's registration gives the shim each member as it finishes, and as `AddGetter`,
  `AddSetter`, and `AddMethod` replace one; a member's body is given its object, so the same
  body is a method's Luau function, which reads the object from its first argument.
- Every call into the library found its State under the process's lock of States and asked the
  thread's id: some 20 ns, more than once a crossing. The States are now in fixed chunks too,
  read with no lock: a slot's handle, owner thread, and State. Only the thread that made a
  State uses or closes it, so once the handle and owner are the caller's, it's the caller's own,
  and no other thread frees it meanwhile; the chunks are never freed, as a reader may be in one.
  A thread-local table was tried first, and was slower: MinGW's thread-locals are emulated, a
  call each.
- Measured (tests/bench, release, the user's PC), a script's reach in ns, before and after: a
  getter 357 and 51; a setter 394 and 61; a method of one argument 449 and 73; a plain function
  of the program's 56 and 38. The program's own calls went with it: a script's function of two
  called 333 and 240, a table's field 444 and 360, a buffer's number 249 and 175, which L3, L4,
  and L5 take further.

## 0.2.0, the game's rework, L5 and L4 in part: a buffer's bytes reached directly, fewer calls a crossing (2026-11-27)

- L5: a LuauBuffer wrote a number by making an array of its bytes, opening a frame, pushing the
  buffer by its reference, and copying them in: 249 ns, 175 after L1. Luau never moves a buffer
  nor changes its length, so `fbl_buffer_data` gives where its bytes are, once, as the handle's
  made, and the handle reads and writes them there, a view of them, asking only that its State is
  open, as every use did: 18.6 ns. The handle's reference keeps the buffer alive meanwhile.
- L4, in part: closing the outermost frame asked the library twice what Luau had collected, each
  time; `fbl_frame_end` closes it and says, in FBL_PENDING_ bits, so the program asks only when
  there's something; and a number's read is one call, its type asked only for what isn't one. A
  script's function of two, called from the program: 240 ns after L1, 161 with a budget and 130
  with none.
- What's left of L4's (C++, straight on the library: 122 ns with a budget, 92 with none): the
  call's resume of a runner coroutine, which lets a call's code meet a yield as an error and
  keeps a call's globals the main thread's, and its reset, about 60 ns; and the clock read that
  starts a call's deadline, about 30 ns with its atomic store (steady_clock costs 22 ns on this
  PC; QueryPerformanceCounter 15; rdtsc 7). Each is a design of its own, for after L3.

## 0.2.0, the game's rework, L3: a set of a table's fields in one call (2026-11-27)

- The rework keeps a thing's own properties in a Luau table, which a script reads at 1 ns, and
  which the engine reads all of to save it and to tell clients: a field at a time was 355 ns,
  444 at 0.1.2 here, 290 after L1, L4's part, and L5.
- `lua.NewFields(names)` makes a `LuauFields`: the names, interned once in a table of the
  State's, which any table of the State's is read or written by. `GetFields<T>`,
  `RawGetFields<T>`, `SetFields`, and `RawSetFields` take every field of those names in one call
  into the library (`fbl_table_get_fields`, `fbl_table_set_fields`), each value as a T, or a
  LuauValue for fields of any type; a conversion error names the field. A raw read runs no code,
  and its room is made first, so it's read with no protected call and no time budget; a read
  through the metatable, and any write, which can raise or need memory, are protected.
- Values for a different count of names, and fields of another State's, are the program's
  mistakes, and panic, as other handles' do.
- Measured (tests/bench), ten number fields at once, a field: read raw 39 ns, through the
  metatable 52, written raw 34; one at a time, 290 to 300. Most of the 39 is each value's
  conversion in FutureBlitz; a numbers-only read into a Float64 buffer would take it to a few,
  if the game wants it.

## 0.2.0, the game's rework, L4: a program's call of a script's function (2026-11-27)

- Measured from C++ straight on the library, a script's function of two cost 122 ns with a
  budget, 92 with none, after L1; three things in it were the shim's own, and are gone:
  - Each outermost call asked where its thread's native stack ends, a thread-local, which
    MinGW emulates, two calls each time. A State runs only on its own thread, so it keeps its
    thread's, found as it's made.
  - A call that ended reset its runner thread, which clears its whole stack, and gives back
    what a deep call grew the stack and its call frames by, to be grown again the next call. A
    call that returned has closed its frames and upvalues, and what's above its stack's base no
    script reaches, and Luau's collector clears it, so the runner is only cut back to its base;
    one that fails, or yields, is still reset. A test has a deep call's second run need no
    memory, which fails with the reset.
  - The budget's clock was steady_clock's, through winpthreads, 22 ns on this PC: on Windows
    it's QueryPerformanceCounter's now, 15, with no division at its usual 10 MHz, for every
    deadline, the watchdog's too.
- And the package took its State from a weak reference four times a call; it takes the slots'.
- Now, from FutureBlitz (tests/bench): 118 ns with a budget, 105 with none, from 310 at 0.1.2.
  From C++: 85 and 68. What's left of the budget's, about 17 ns, is the clock read that starts a
  call's deadline and its store for the watchdog. It could go too, if the watchdog stamped a
  call's start as it first sees it, ticking at a sixteenth of the budget while calls run: a call
  would then pay one store, and a runaway one would stop up to two ticks past its budget, not
  within a millisecond. That trades the budget's precision for 15 ns, so it's the lane's and
  the coordinator's to ask for; it isn't done.

## 0.2.0, the game's rework, L6 and L9 of the definitions, and why not L7's names and L8 (2026-11-27)

- L6: a game gives its scripts libraries, `Doors.Near`, which Definitions wrote as a table of
  anything. `SetFunction` and `SetAsync` take a name of two parts now, which sets the second in
  the global table of the first, made when there's none, and Definitions declares the library as
  a table of its functions' types, `declare Doors: { Near: (a1: number) -> boolean, ... }`. A
  name with a dot was a global no script could name, so nothing that worked changes. One that
  isn't two Luau names panics; a library's name that holds what isn't a table is a CONVERSION
  error.
- L9: `AddDefinitions(files)` adds several files as one, joined in their order, so one can name
  a type another declares, which Luau's definitions resolve in one file and not across two. An
  error's line comes apart from its message (`fbl_check_definitions_at`), and the package says
  which file and which of its lines.
- L7's parameter names and L8's docs need FutureBlitz's reflection to give a Method's parameter
  names and its `///` doc, which it doesn't: `m` has Name, Has, Attribute, and Call. That's the
  fb lane's, sent to the coordinator with fbengine-notes/luau/reflect_names/; Definitions keeps
  `a1` and no docs until it can. A function argument's own signature, `(e: HurtEvent) -> ()`,
  needs a typed callback, which the package hasn't: a LuauFunction is any function.

## 0.2.0, the game's rework, L7's records (2026-11-27)

- A record a function or member takes or gives was `any` in Definitions; the kit wants options
  tables declared, `export type StainOptions = { size: number?, ... }`. LuauType has a static
  `LuauDeclare(records)`, empty by default, which LuauRecord's answers by For Field: each field's
  key as std's Save writes it, by its @Rename, its type's @RenameAll (read by `T.Attribute`), or
  its name, its type's name, a @Skip one left out, and a @Flatten one's fields in its place, one
  level. Save's keys are the compiler's, with no public way to ask for them, so the package
  follows @RenameAll's documented rule itself, and a test holds what it declares to
  `Save(value).Keys()` for a type of each of three styles, names like `HTTPPort` and `Far2Away`
  among them.
- SetFunction, SetAsync, Set, and Register's member loops call it for each of their types, and
  Definitions writes each record as an exported type before the registered ones, a key that isn't
  a Luau name in brackets. A record that's a field of another is named by its own name, and
  declared when something else takes or gives it, or is `any`: For Field's Where lines are
  constraints, not a filter, so a record's fields can't be gone into as records.
## 0.2.0, the review of the rework's crossings: the time budget's findings (2026-11-27)

- 1, from before 0.2.0: a driver's turn counts as a call, so the resumes in it are none of them
  outermost, and none set the native stack's floor, which the interrupt guards against: nested C
  calls in a turn on a small stack crashed. A turn sets the floor as it begins, and clears it as
  it ends. Its test, a turn's script nesting string.gsub's callbacks on a 256 KB thread, crashes
  without it.
- 3: the watchdog's thread runs at Windows' time-critical priority, and elsewhere at SCHED_FIFO's
  most when the system lets it, which Linux gives only a process that may have it. With every
  core of 32 busy, a 20 ms budget ran 41 ms at worst and 23 on average, 45 and 27 without: what's
  left is the runaway script's own thread waiting for a core, as the timeout comes at its next
  safe point. No test: what it measures is the machine's load, which CI's runners share.
- 4: the watchdog's thread runs in the library until the process ends, so the library pins itself
  as it starts it (GetModuleHandleExW's PIN, or dlopen's RTLD_NODELETE), and the header says so.
  A test loads the library, makes a State with a budget, lets go of the library, and finds it
  still loaded; it passes without the pin too here, as the C++ runtime holds a library while a
  thread's thread-locals it made wait for their destructors, which the pin doesn't depend on.
- 5: the watches of States closed without a call heaped up while the watchdog had nothing to wake
  for; they're swept as a watch is added. Its test, 200 States made and closed, fails without it.
- 6, 7, 8, the tests: the stale mark's is seen, through a program function the second call runs,
  which finds its State's watch's mark isn't the call's; the wake's waits until the watchdog
  waits for the minute-long deadline; and a turn of a budget past the clock's, and of a hundred
  years, finds the watchdog woken twice at most in 100 ms. Its waits are at most an hour now, so
  a deadline years away is one the system takes; Windows took the hundred years' without, so
  that test passes without the clamp too.

## 0.2.0, the review of the rework's crossings: the members' and the slots' findings (2026-11-27)

- 9 and 11: a type's own __index, __newindex, and __namecall, for a name that's no member, were
  called through lua_call from the shim's C function, so the program's error was raised where
  that C function was, losing "chunk:line: ", and a __namecall's yield met a C call's boundary.
  The shim calls the program's function from its own frame now, as Luau called it before, by its
  number, which its closure's box holds; a Luau function in its place is still lua_call's. The
  header says a program's can yield and a Luau function's can't. Tests: the four errors' whole
  messages, "mod:2: Player has no member named 'secret'" and the others, and a type's own
  __namecall that yields from a coroutine; each fails as it was.
- 13: a member's name is kept alive by the State's table of names, as the shim finds a member by
  its interned string's pointer. A test gives one by a name no script has, collects twice, and
  reads it from a chunk loaded after; it fails without the table's keeping it.
- 2: a State a thread left open, as the thread ended, passed for a later thread's that the system
  gave the same id, its stack's end too. A thread's first State makes a thread-local whose
  destructor, as the thread ends, makes its open States no one's, in the slots and the fast ones,
  so no thread uses them; forgetting a fast slot clears its owner too. The test makes a State on
  a thread that ends, and finds it no one's, which fails without it; it also makes threads until
  one has the ended one's id, which Windows didn't give in 2,000 here, so that half warns.

## 0.2.0, the review of the rework's crossings: the crossings' findings (2026-11-27)

- 2, its floor: a State keeps its thread's stack's end, found as it's made; with a thread's open
  States no one's once it ends, no other thread uses it, so the floor's always the caller's own.
  A turn's floor comes from it too.
- 10: a LuauFields kept the caller's array, a reference, which a change made after desynced from
  Luau's table of names. It keeps a copy, and Names gives one. Its test changes both arrays and
  reads the fields as they were made; it fails as it was.
- 12: a set past 8,000 or so names failed for want of Luau's stack, as "not enough memory".
  NewFields panics past 4,096, saying so, and the library refuses as many, saying so too; the
  values' last slot is summed in 64 bits, so a first slot near the largest is a misuse, not a
  wrap. Tests: a C++ one of 5,000 names and of a first slot of INT32_MAX, and a panic test of
  5,000 names; each fails without its check.
- 14: a number's read went to fbl_frame_number first, which, for a Luau integer, made and kept an
  error's message each time. `fbl_frame_to_number` gives a slot's type and its number, a Luau
  integer's too, in one call that sets no error. Tests: the C++ one's, and a package one that
  finds the last error unchanged by an integer read as a number, which fails as it was.

## 0.2.0, the game's rework, the calls again, after the game's timing (2026-11-27)

- The scpcb-x lane timed 524355f in its trial: a script's call of a method of one argument 87 to
  91 ns there, and the program's call of a script's function of two 144 ns, the last between
  SCP-173's tick of 5.6 us and its gate of 5. Each crossing still made calls into the library it
  needn't: the callbacks are told the frame's count of arguments now, so an argument's read
  doesn't ask; a result's left on top of the arguments, FBL_ONE_RESULT, or none, FBL_NO_RESULTS,
  as a C function's results are, not after emptying the frame; a handle's use opens its frame
  with its reference's value in one call, fbl_ref_open; and a call's runner thread is kept by
  pointer, not read from the registry each time.
- tests/bench, release: a plain function 38 to 31 ns, a getter 51 to 45, a setter 55 to 44, a
  method of one argument 62 to 52; the program's call of a script's function of two 118 to 99
  with a budget, 105 to 82 without. The API had no users to keep, as the lane said, so the
  callbacks' signatures changed.

## 0.2.0, the game's rework, L7's names and L8's docs, on fb's reflection of them (2026-11-27)

- FutureBlitz master (ab86ddeb, the coordinator's finding 44) reflects a Method's parameter names,
  `m.ParameterNames`, and a member's and a type's `///`, `.Doc` and `T.Doc`. Register's member
  loops give each Method's names and doc to its declaration, a record's fields their docs, and a
  registered type and a record their own, and Definitions writes a method's arguments by their
  names, `function Open(self, force: number, from: string): boolean`, where each is a Luau name
  and not `self`, `a1` and so on where it isn't, and each doc as `---` lines over what it's of, an
  empty line `---`, which Luau's checker passes over and an editor shows.
- A function set by SetFunction keeps `a1`: a Func value has no names, which the coordinator has
  with the user. luau-lsp's docs JSON isn't written: it reads `---` over a definition too.
- On its own branch, dev/0.2.0-docs, as it needs fb 1.5.0, which isn't released; built and tested
  with a dev fb from ab86ddeb, which says it's 1.4.0. project.toml's `fb = ">=1.3.3"` becomes
  `">=1.5.0"` when 1.5.0 is out, and luau isn't released on a dev fb.

## 0.2.0, the review of the definitions (524355f to beea847): its 12 findings (2026-11-27)

- 1, 2: a record's field is declared as what crosses through std's Save and Load, which isn't
  what an argument crosses as: std's vectors as tables of their components, a `UInt8[]` as a
  buffer (RecordTypeText).
- 3, 6: a record's keys are Save's own, `Save(Load(empty)).Keys()`, which Load gives every field
  of, where they're one for each field, matched in order; a @Flatten is followed through any
  depth. On fb ab86ddeb, `f.Attribute(Rename)` already gives each field its @RenameAll key, its
  base's for an inherited one, so the keys were right before; Save's make them not depend on it.
- 4: Load takes any field missing, as its default or its zero, so a record a function takes from
  a script has every field optional; one the program only gives has each as Save writes it; one
  that's both is declared as taken. The hook says which (LuauDeclare's `taken`).
- 5: a record is kept by its type's id, so another of its name, from another module, panics as
  it's declared, and so does one of a registered type's name, either way round.
- 7: a library can't be named as a global of Luau's own, or `task`: that panics. A library's
  functions on a table the program set keep its declaration, with `[any]: any` for its other
  keys, and a later Set of the global replaces the library's functions' declarations.
- 8, 9: a bracketed key's quotes, backslashes, and line ends are escaped; a doc's lines end at
  a `\r` too, as Luau's lexer ends a comment there.
- 10: a definition set's syntax error is blamed on the file that doesn't parse alone
  (fbl_check_parse_definitions), at its own line, so an unclosed one is its own, not the next
  file's; an error with no line says the set's name and no ":0"; each set loads as a module named
  by its files' names.
- 11, 12: tests of a three-part name's panic, the member callback's count with its object, and
  the fuzzer's new results, fbl_ref_open, and the new calls; SetAsync's doc says two-part names,
  the CONVERSION error, and the panics, as SetFunction's does.
- After the lane's timing of 879cf60 (their call of a script's function 133 to 146 ns against
  this bench's 99): their call passes a piece's table and an object of the program's. tests/bench
  has that shape now, 129 ns: the table costs 9 over a number, the object 26, a Map lookup by its
  identity, 11 ns in FutureBlitz, and the library's lookup of its userdata in the weak table of
  objects. A held reference is now a flag by its number, not a hash set's, and a registered
  type's registration is found by its id in an array, not a Map: 124 ns. What's left is finding
  the userdata Luau has for the object, which a game skips by passing the object once, as a
  field of the piece's table, and the piece's table alone each call.
- CI's Windows Release build (MSYS2's UCRT64 GCC) failed finding 2's test: a thread's open
  States weren't made no one's as it ended. Its destructor matched them by the thread's id, from
  std::this_thread::get_id, which under winpthreads, as a thread-local's destructor runs after
  its own thread's teardown with native thread-locals, is a new thread's id by then; here, with
  emulated ones, it ran before. The thread-local keeps the handles of the States its thread made,
  room for each taken before the State's slot, each forgotten as it closes, and its destructor goes
  by them, comparing no thread's id.
- CI's Linux and macOS package tests failed now and then on a State made with a microsecond's
  budget: its constructor threw TIMEOUT. Its own setup runs Luau's code, print's wrapper made by a
  chunk and `typeof(print)`, under the State's budget, which a busy machine's preemption passes;
  and the `typeof`'s timeout, swallowed, would have left Luau's own print. The setup isn't the
  program's call to time: `fbl_state_budget_held` holds a State's budget off, refused while a call
  runs, and both constructors hold it around their setup. A test makes 300 States with a
  microsecond's budget and checks print goes to the program's printer; it failed on the code before
  on a quiet WSL.
- CI's macOS arm64 failed "a check's modules share its time limit" now and then: one check of
  eight modules against four limits, which a loaded runner's jitter passed. A check given a limit
  per module takes eight or more, as each module runs to its own; with the one deadline, about
  two here. The test takes the least of three checks, as load only adds, and holds it to six.
  With the shared deadline taken out, it took sixteen.

## 0.3.0, the game's L11 and L12 (2026-11-28)

- **A State with a registered type's Methods goes when dropped (L11):** it already did. The
  game's State was kept by a function of its own, `__kit_get_property`, which captured the State
  strongly; the State keeps its functions, so the two kept each other. The leak report then lists
  the State's `LuauFunction`s, one per Method of a registered type, which looked like the cause.
  A `LuauFunction` and a builder hold their State weakly. Nothing changes in the code; a test
  drops States with a type of Methods that take arguments, throw, and take a `LuauValue`, and the
  guide's lifetimes section says a function that captures its State is a cycle, and what the
  leak report shows of one.
- **`T?` still doesn't cross (L12):** fb 1.5.0 still refuses an Extend of a `T?`, and the For
  Method loop over `Func(): R` still takes a `T?` result (both programs in fbengine-notes/luau,
  rerun), so finding 140 stands with fb. Meanwhile `LuauValue.Nil()` is a nil of no State's, which
  goes to any, and `LuauValue.Of(table)` a table's value of its own State's, so an object the
  State keeps gives a table or nil with no State to hold. They're in 0.3.0, which isn't
  published yet.
- **A compile test's check runs with no budget:** "a compile past the time budget is a timeout
  once it returns" failed once in verify, its `assert(loaded == false)` a timeout: a call of its
  own under the test's 1 ms budget, which a busy machine's preemption passed. It didn't fail
  again in 80 runs, alone or with every core busy, so it fails first only as verify ran it. The
  check now holds the budget off, by `fbl_state_budget_held`, as 0.2.0's setup does.
- **The review's nits:** `LuauValue.Of(table)` says it goes only to the table's own State, and
  panics given to another, as the table does; the guide says the State keeps its functions while
  Luau holds them, which a `Wrap`'s isn't always. Not done: `Read<T>()` of a State-less nil
  without a scratch State. What a nil reads as is T's own `FromLuau`'s to say (a `LuauNil`, a nil
  `LuauValue`, or a CONVERSION error worded by T), which needs slots, so a short cut would copy
  each type's rule. A `Nil()` goes to Luau by `ToLuau`, which reads nothing, and `IsNil` reads it
  with no State; a copied value read after its State closed takes the same path, as before.

## 0.3.0's nightly, and what its notes said (2026-11-29)

- **The sanitizer run's leak is the test's own:** "a State its thread left open isn't a later
  thread's of the same id" leaves a State open on a thread that ends, on purpose, and nothing can
  close one that's no one's, so LeakSanitizer counted it, every night since 0.2.0. Its State is
  made under `__lsan::ScopedDisabler` in an address-sanitized build, GCC's by
  `__SANITIZE_ADDRESS__` and Clang's by `__has_feature`. Failed first under GCC's ASan in WSL,
  292856 bytes in 20 allocations, as CI; passes after, with the other state tests.
- **The READMEs said each function's argument names are declared:** a registered Method's are; a
  `SetFunction`'s keep `a1`, and a `///` on it isn't written, as fb gives a Func value no names
  (above, 0.2.0's docs). Found running the installed 0.3.0. The READMEs now say so; 0.3.0's
  package has the old wording until the next one.

## The game's names for the definitions (2026-11-29)

The scpcb-x lane asked for three, so the package's definitions can replace the kit's
hand-written `.d.luau`.

- **A registered type's Luau name is `Register<T>(luauName)`'s:** a Class's FutureBlitz name
  isn't always the one a mod should see (the kit's `KitPerson` is the API's `Person`). It's the
  name everywhere a script sees one: `typeof`, the `__type` Luau's errors use, the package's own
  "expected Person", and Definitions, where each argument, result, and global of the Class's
  type says it too. The program's own panics keep the Class's name. It's Register's argument,
  as the lane asked, not an attribute on the Class: the registration is where a program says
  what a mod reaches, and a Class of another package's can be named too. `""` is the Class's
  own, so a 0.3.0 call is unchanged. The State keeps each type's Luau name by
  its TypeName, `TypeNames`, and DeclaredTypes by the Luau name. It panics for a name that isn't
  a Luau name, one of Luau's own types (`number`, `vector`, ...), another registered type's, by
  either name, or a record's, and for T registered again by another name; again with `""` or
  the same name it's the same builder.
- **A function's doc and argument names are `lua.Describe(name, doc, parameters)`'s:** fb gives
  a Func value no parameter names, and a lambda no `///`, so they're the program's to say. A
  separate call rather than an argument on each of SetFunction's 64 shapes, and it describes any
  global the program set, a value's doc too. Binding a library from a Class's Methods, so
  reflection names them, was the other way asked; it would be a second Register, over Methods a
  script calls with no object, for what one call does. Describe panics for a name the program
  didn't set, parameters of a value, of a LuauFunction's any arguments, or of another count, and
  a parameter that isn't a Luau name, is `self`, or repeats. Setting the global again forgets
  it, as Redeclared does a library's functions. A global's doc is written over its `declare` now
  too, as a library member's was.
- **The review's eight, before landing:** a library's doc, which Describe took and Definitions
  didn't write, is written over its `declare`, a library the package made taking one too, kept
  apart, as it has no global of its own, and forgotten when its global is set again. A Map's
  conversion error names a registered type by its Luau name, `Map<String, Person>`, by the
  State's `ScriptName`; the other conversions name no registered type (there's no array or `T?`
  LuauType). `typeof`, which a type reads as `typeof(...)`, and the new solver's type functions,
  `keyof`, `rawkeyof`, `index`, `rawget`, `setmetatable`, and `getmetatable`, can't be a type's
  Luau name. A doc that holds a NUL, which would end Luau's comment and cut the definitions,
  panics in Describe; a `///` can't hold one. A Register that fails, as for memory, takes back
  what it recorded, its Luau name, declarations, and doc, by `Unregistered`, so it can be
  registered again by any name and Definitions doesn't declare an empty type; the loops stay in
  Register, in a `Try`, as fb doesn't pass `For Method`'s `Where`s through another generic
  Method. A type of one Luau name from another module keeps what the failed one declared in it.
  The tests the review found weak are tightened, and its untested branches tested.
- **An options record that accepts nil (`{ epitaph: string? }?`) waits on fb:** it needs
  `Extend T? Implements LuauType`, finding 140, which fb 1.5.0 still refuses. Until then an
  options argument is a `LuauValue`, `any` to the checker.

## A time budget set after the State's made (2026-12-02)

- **`LuauState.TimeBudget` is a property, set while no call into the State runs**, for
  scpcb-x's gap: one budget for every call, sized for a tick, cut short a mod's start, one call
  that requires 266 modules, in a debug build. Setting it is what the game asked first, and the
  smaller change: a start gets seconds, and each call after it milliseconds. A budget for each
  call, an argument on Run, Evaluate, Call, and each of their shapes, was the other way asked,
  for what one property does; the game can set the budget around any one call. Set inside a
  call, or a driver's tick, which the shim refuses as it does holding the budget off, it panics,
  as a budget below 0 does; a State made without a budget makes its watchdog's watch when it's
  given one. The new budget is each call's from the next on, and a driver's tick's.

## A loose parameter's Luau type (2026-12-14)

- **`@LuauTypes("opts: KillOptions?, id: SoundId")` on a marked Method**, for scpcb-x's 68
  bound methods whose `LuauValue` options show `opts: any` in a modder's editor. One attribute on
  the Method, as fb has no attributes on parameters and a declaration has each attribute once,
  so its text lists each parameter it names, as Luau's own parameters read; Register parses it at
  the parameters' top-level commas, a function type's `->` closing nothing. A builder call, as
  `Describe` is for globals, was the other way; the attribute keeps the type beside the Method
  it's true of, as `@LuauExpose`'s name is.
- **Only a `LuauValue`, `LuauTable`, or `LuauFunction` parameter takes one:** they're what Luau knows loosely, and a type named for one narrows it; another's type
  Luau knows exactly, and a name over it could only say what the Method doesn't take. The type is
  Luau's text, unchecked by the package, as the game's own definitions declare it; Luau's
  checker checks it with them. The Method takes what it did: the name changes only what the
  definitions say, so a script that passes another value still reaches the Method, which is the
  program's to check.
- Register panics for text that isn't a list of `name: type` on one line (a part without its
  colon, name, or type; brackets that don't close; a line's end or NUL, which would end the
  declaration), a name that isn't the Method's parameter, one named twice, and a parameter of
  another type. One of them Null, `LuauValue?`, isn't a LuauType while fb's finding 140 stands,
  so no Method of one registers; it takes a type with a test once fb fixes it. A global's or a
  library function's parameter takes no Luau type yet: Describe
  names them, and the game asked only for bound Methods.

## A loose result's and property's Luau type (2026-12-14)

- **`Returns` on `@LuauTypes`, `@LuauTypes("name: string", Returns: "Door?")`**, for scpcb-x's
  30 bound Methods that give a `LuauValue` and 55 getters of one, which a modder's editor shows
  as `any`. One attribute for every Luau type a Method names, its parameters' positional as
  before, so 0.6.0's spelling stands; a getter's field type is its result's, `@LuauTypes(Returns:
  "Zone")`, and a setter's its parameter's, `@LuauTypes("value: Zone")`, as each is its Method's,
  rather than a type on `@LuauGet` and `@LuauSet` that would be a second way to say one thing.
  A property whose two Methods name one type is that type; two types, `read` and `write`, as a
  property of two FutureBlitz types is.
- **The same rule as a parameter's:** only a `LuauValue`, `LuauTable`, or `LuauFunction` result
  takes one; the text is Luau's, unchecked but for its shape. Register panics for a `Returns`
  that isn't one type on one line (empty, a line's end or NUL, brackets that don't close, or a
  comma outside them, as `Door, string` would be two results where a Method gives one), one on a
  Method or setter that gives nothing, a result of another type, and a getter's `LuauTypes` that
  names a parameter, as it has none. An empty `Parameters` or `Returns` names nothing.

## A time budget of the thread's processor time (2026-12-17)

- **`LuauOptions.BudgetClock` and `LuauState.BudgetClock`, `WALL` or `CPU`**, for scpcb-x: on a
  PC that was paging, a call of 130 ms of work went past a 5 second budget twelve times in a
  minute, each stopped half-way though its script did nothing wrong. `CPU` counts the processor
  time of the thread that makes the call, user and kernel, so a wait for the disk or for a
  processor isn't counted, and a tick's budget can be milliseconds. `WALL` stays the default, and
  `Sandbox()`'s, so no program's budget changes under it; set again while no call runs, as
  `TimeBudget` is.
- **The watchdog stays, and the clock's deadline is when to look:** a thread's processor time
  can't pass the clock's, so the budget can't be spent before the clock's deadline; there the
  interrupt reads the thread's time, and short of the budget moves the deadline on by what's
  left, at least a millisecond, so the watchdog is woken at most about once a millisecond. A
  safe point still reads only a flag. A thread that waits runs no safe point, so its wait costs
  nothing. Polling the thread's time from the watchdog was the other way, and can't be done
  for another thread cheaply on every system.
- **Windows counts QueryThreadCycleTime's cycles, as time**, at the rate the time stamp counter
  has run against QueryPerformanceCounter since the library loaded, where the counter is
  invariant, as on every x64 processor of the last 15 years (Chromium's ThreadTicks does the
  same). GetThreadTimes, the other way, is counted at the system timer's ticks, 15.6 ms by
  default, and charges a whole tick to a thread that runs at one, so a 2 ms call could read as
  15.6: a false timeout of the kind this is for. It's left only for a processor without an
  invariant counter, and said. Linux and macOS have CLOCK_THREAD_CPUTIME_ID.
- A call whose thread waits on another thread, as a function of the program's might, counts
  nothing while it does; the program bounds its own waits. A check on another thread than the
  one that began the call, which a State doesn't do, counts the clock's time, as one thread's
  processor time says nothing of another's.

## A CPU budget's thread time read at the deadline, not at each call (2026-12-17)

- **0.8.0 read the thread's processor time as each call began**, and QueryThreadCycleTime is a
  system call, about 250 ns on Windows, which doubled a small call's cost: scpcb-x's tick of a
  few hundred calls went from 0.35 to 0.58 ms with `CPU`, so it couldn't turn it on.
- **Now a call reads nothing as it begins:** the thread's time is first read when the clock's
  deadline passes, which a call of its budget's work never reaches. The call can't have had more
  of the processor than of the clock, its budget, and it's given its whole budget again from
  there, so it's never stopped short of its budget, and has at most twice it. That's loose, and
  fine: the budget is a guard against a script that never returns, not a meter. A `CPU` call
  costs what a `WALL` one does.
- Guessing the call's time before the deadline, as a share of the clock's, would be tighter, and
  could stop a call short of its budget, which is what `CPU` is for not doing.
