# luau

[Luau](https://luau.org) scripts in a FutureBlitz program: scripts a program didn't write, like a
game's mods, sandboxed, with a typed API where Luau's stack is never seen.

```toml
[dependencies]
luau = "0.6"
```

```vb
Import std.core
Import luau

Local lua = LuauState()
Try lua.SetFunction("add", Function(a: Int, b: Int) => a + b)
Print(Try lua.Evaluate<Int>("return add(2, 3)"))      // 5
```

- Values that cross by their types, records as tables, tables and functions as handles, and
  functions both ways, throwing ones too, with Luau's tracebacks kept.
- Classes registered by compile-time reflection, exposing only what's marked.
- A sandbox by default, without asking: a memory limit of 256 MB and a time budget of 10
  seconds a call, globals of each script's own over shared ones frozen at the first script, no
  loadstring, getfenv, setfenv, or native code, and no file or OS access unless the program
  gives it. `LuauOptions.Sandbox()` adds what mods want: 64 MB, 50 ms a call, and 1,000 waits.
- Luau's threads on FutureBlitz's schedulers, so a script's `task.wait(2)` waits as an Await
  does, and an Async Function a script calls is waited for, once the program has called
  `lua.Start()`, which runs a State's waits until it closes.
- `require` over files the program gives, bytecode compiled ahead and signed by the build's
  Ed25519 key, native code where Luau's code generator runs, and Luau's type checker, which
  checks a mod against the API the program gives it.
- Fast where a game crosses most: a script reads an object's field in about 45 ns and calls
  its method in about 50; the program calls a script's function in about 100, reads a set of a
  table's fields at once in about 40 ns a field, and writes a buffer's number in 19; and a time
  budget costs a script's loops nothing, a watchdog thread stopping a runaway call within about a
  millisecond of it; `LuauBudgetClock.CPU` counts the thread's processor time, so a paging PC's
  waits don't stop a script.
- For mods that change each other's pieces, `LuauOptions.WritableModules` leaves a required
  module's table as its script made it; a library of the program's is `SetFunction("Doors.Near",
  f)`; and the definitions a State writes declare its libraries, its records as their tables'
  types, and load from several files at once, with each registered Method's argument names and
  each `///` doc of a registered type's and a record's; `Register<KitPerson>("Person")` gives a
  type the name a mod knows, `lua.Describe` a function its doc and argument names, and
  `@LuauTypes("opts: KillOptions?", Returns: "Door?")` a `LuauValue` parameter, result, or
  getter the type the game's definitions declare.

[The guide](https://github.com/hlpdev/fb-luau/blob/master/docs/guide.md) goes through each part
with a program that runs.

Needs fb 1.5.0 or later, on Windows x64, Linux x64 and arm64, or macOS arm64 and x64. Apache-2.0;
in its library, Luau is MIT (notices/luau.txt), and on Windows MinGW-w64's winpthreads is MIT
and BSD-style (notices/winpthreads.txt).
