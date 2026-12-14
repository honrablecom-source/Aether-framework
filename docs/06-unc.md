# 06 — The function surface: sUNC, UNC, and what "100%" actually means

An executor that runs `print("hi")` is a demo. An executor that runs the scripts people actually
paste is a compatibility project, because those scripts assume a few hundred globals that Roblox does
not provide and every executor implements differently.

Two conformance suites exist. Knowing the difference saves a month.

## UNC

The older one. A long list of `identifyexecutor`, `getgenv`, `readfile`, `hookfunction`,
`replaceclosure`, `getrawmetatable`, and so on, plus a handful of behavioural checks (does
`setreadonly` actually prevent writes; does `hookmetamethod` survive a recursion guard). It is
mostly a *presence* test with a few *behaviour* tests sprinkled in.

## sUNC

The current one, and much stricter. Roughly 200 named checks organised by area, and the majority are
behavioural rather than presence checks:

| area | examples of what it verifies |
|---|---|
| environment | `getgenv` returns the same table to every caller and is not a copy; `getrenv` is the real global table |
| filesystem | `readfile` on a nonexistent path throws a specific error string; `writefile` round-trips binary data including NUL bytes; `listfiles` includes directories with a trailing separator |
| closures | `newcclosure` hides the original in `debug.getinfo`; `iscclosure` / `islclosure` report truthfully after wrapping |
| metatables | `getrawmetatable` returns the real metatable, not a proxy; `setreadonly` on it takes effect |
| instances | `getconnections` returns live signal objects whose `Disconnect` actually stops the event |
| debug | `debug.getconstant`, `debug.setconstant`, `debug.getupvalue` on a Roblox `Proto`, with correct error behaviour on bad indices |
| script | `getscriptbytecode` returns a real bytecode blob that recompiles; `getscriptclosure` returns a callable |
| drawing | `Drawing.new("Square")` produces an object whose properties drive a real render, and `Remove()` cleans up |
| input | `mousemoverel` moves the cursor; `isrbxactive` reports focus correctly |

The suite is unforgiving about *shape*: not just "does `readfile` exist", but does it throw the exact
error type and message the reference implementation does, because scripts `pcall` around those
messages.

## What this repo's module actually provides

The module is a rebuild of the Vynx/Special source tree against the Luau VM, with the environment
libs split by area (24 directories, ~345 files):

```
RBX/environment/libs/
  actor  bit  cache  closures  crypt  debug  drawing  drawingimmediate
  filedialog  filesystem  http  input  instance  luastateproxy  metatable
  miscellaneous  oth  raknet  rconsole  reflection  regex  script
  signals  websocket
RBX/environment/{hooks, yielding}
RBX/{execution, security, task_scheduler, ui}
```

`miscellaneous.cpp` alone is 103 KB — that is the grab-bag where most of the small UNC functions
live. `signals.cpp` is 94 KB, which is `getconnections` / `firesignal` and the compound-signal
handling that most implementations get wrong. `raknet.cpp` (61 KB) is the network-level layer used
for the teleport handler.

## The honest part

**Nothing in this repo has been run against the sUNC test suite.** The suite runner that came with
the source tree is written for a different machine:

- it hardcodes an absolute user path for its fixtures,
- it hardcodes a specific place ID,
- it asserts an expected pass count of 86 against a suite that now has ~200 checks, which means it
  was written for an older revision of the suite.

So the module builds, exports `AetherStart`, and the environment is complete enough to compile — but
"100% sUNC" is a claim this repo cannot make, because the client never ran it. A pass count is a
measurement, not a feature list, and inventing one is how executor projects end up shipping a
README that lies.

What it would take:

1. A working injection (see [03](03-hyperion.md)) — nothing below this line can be tested without it.
2. The suite copied to `%LOCALAPPDATA%\Aether\Workspace`, paths parameterised.
3. Run it, read the failures, fix them in order of how many scripts depend on them.
4. Record the pass count in this file, with the suite revision hash next to it.

## How an exploit thread differs from a Roblox thread

Worth stating because it drives a whole category of sUNC failures. Roblox scripts run with an
identity level (`RobloxScript`, `LocalUser`, and so on), and every API that can do something
privileged checks it. An executor thread starts with a different identity, so two things have to be
true:

- the module must set its own threads' identity high enough for the APIs it wraps, and
- the wrapped functions frequently need their identity check patched, because the check reads the
  identity at the call site rather than the caller's thread.

That is why `miscellaneous.cpp` and `reflection.cpp` are enormous: a large fraction of the code is
reimplementing the same API at a higher privilege level rather than reusing it.

## Failure modes that look like success

A few that are easy to mistake for progress:

| symptom | what it actually means |
|---|---|
| every function exists, `print` works, scripts do nothing | the VM ran once on a captured `lua_State` and the scheduler job was never re-hooked |
| `hookmetamethod` works until the script yields | the hook is on the C closure, not the metatable slot; a resume rebuilds it |
| `getconnections` returns tables with right-looking fields | the signal objects are copies; `Disconnect` does nothing |
| `Drawing.new` succeeds, nothing appears | the renderer was initialised before the client's overlay existed (`graphics->initialize()` needs the client's swapchain, not our own) |
| half the suite passes, half throws the same error | a single shared helper (usually the argument checker) throws the wrong error type |

The last one is the most common and the most expensive, because it looks like 100 independent bugs.
