# 01 — Anatomy of an executor

An executor is three programs wearing one trench coat. Understanding which part is failing at any
moment is most of the work.

```
+---------------------+        named pipe / socket         +---------------------------+
|  Front end          | <---------------------------------> |  Module (inside client)   |
|  Win32 + ImGui      |    "run this script" / results      |  Luau hook + sUNC surface |
+---------------------+                                     +---------------------------+
                                                                        ^
                                                                        | code execution
                                                                        |
                                                            +---------------------------+
                                                            |  Injector                 |
                                                            |  gets the module in       |
                                                            +---------------------------+
```

## 1. The injector

Its only job is to cause code of your choosing to execute in another process. Everything in
[02-injection-primitives.md](02-injection-primitives.md) is about this part.

Two things matter and they are independent:

- **Getting bytes into memory** — `VirtualAllocEx` + `WriteProcessMemory`, or `NtMapViewOfSection`,
  or writing into an existing image. This is almost always possible, including on Roblox.
- **Getting the CPU to execute them** — this is the part the anti-cheat owns. Every mechanism
  (new thread, APC, hijack, pool) has a different detection surface.

Most failed executor projects are stuck on the second, and misdiagnose it as the first.

## 2. The module

Once running inside the client, the module must:

- **Find the Luau VM.** Roblox compiles all scripts into `Script` `Proto` trees owned by a
  `lua_State`. Getting a valid `lua_State*` is the single most valuable offset.
- **Hook execution.** A common shape is to detour the Luau interpreter entry (`luau_execute`) or a
  scheduler job, then run submitted bytecode on a hijacked `lua_State`.
- **Expose the function surface.** `game`, `getgenv`, `firetouchinterest`, `hookmetamethod`,
  `setreadonly`, C closures for file I/O, `Drawing`, and ~200 others. The de-facto conformance
  suite is **sUNC**; **UNC** is the older, smaller one.
- **Escape the sandbox.** Roblox's own threads run with a `RobloxScript` identity; exploit threads
  run with a different one. Many APIs check identity, so the module must either raise the identity
  of its threads or patch the checks.

See [06-unc.md](06-unc.md).

## 3. The front end

Two jobs: text editing and process orchestration. Everything visual is cosmetic, which is why it is
the last thing worth building and the easiest to over-invest in.

The interesting constraint is that the front end is *external*: it talks to the module over a local
socket, because the module is inside a process that must not be blocked by UI work.

## Wiring

```
Aether.exe
  |-- loads AetherModule.dll into the client (see 02)
  |-- connects to 127.0.0.1:<port> opened by the module
  |-- sends: execute(script), gets back: output, error, return value
  `-- keeps the client alive / relaunches it on exit
```

The module's boot contract in this repo is deliberately boring: a single exported
`DWORD WINAPI AetherStart(LPVOID module)` with an atomic once-guard, so it behaves identically
whether it arrived by `LoadLibrary` or by manual map.

## Failure taxonomy

Worth knowing, because the error messages lie:

| symptom | actual cause |
|---|---|
| client hangs at a fixed memory footprint, no window | you repointed a thread that was still inside the loader |
| client survives, module base is 0 | `LoadLibrary` ran and returned NULL — the load was refused |
| thread exit `0xC000071C` | `STATUS_INVALID_THREAD` — the anti-cheat terminated the thread |
| thread exit `0xC000012A` | `STATUS_THREAD_NOT_IN_PROCESS` — the thread was reaped |
| callback posted, nothing ran, process died | the work item ran but its page was not executable any more |
| `entry point is not writable` | the host image is mapped read-only; this is not a permissions bug you can fix |
