# Building a Roblox executor: what actually works

A record of one attempt to build a Roblox executor from scratch against a 2026 client —
what was designed, what was built, what broke, and what the breaks proved.

The interesting part is not the executor. It is the anti-cheat, and the fact that most of the
"techniques" circulating in cheat forums are dead on arrival against it for reasons that are
measurable in about ten minutes if you know what to look for.

Everything here was run on a real, current client. Every claim marked **measured** has a log in
[`evidence/logs/`](evidence/logs/). Claims marked **reported** come from public writeups and are
cited.

---

## The short version

| question | answer |
|---|---|
| Can you inject into an unmodified Roblox client in 2026? | **No.** Not with a remote thread, an APC, a thread hijack, a module proxy, or a manual map. Measured. |
| Why? | Hyperion installs a **process instrumentation callback** that inspects every syscall return by origin. New threads, APC dispatch, and exception dispatch each run through a verifier. |
| Is it the DLL signature check? | **No.** A validly signed Microsoft DLL (`dbghelp.dll`) delivered by the same mechanism is also terminated. It is the thread, not the signer. |
| What is left? | Remove the checks from the binary. That is not a bypass; it is a modified client. |
| Does the thread pool work? | Partially. `NtSetIoCompletion` accepts a fabricated work item — the client survives the post — but the payload page does not survive long enough to be dispatched. This is the most promising surviving avenue and the exact problem a public writeup shows Wave solving. |
| What does this repo contain? | The full design, the working pieces, the working injections primitives, and the evidence for every dead end. |

---

## What an executor actually is

Three parts, and they fail independently:

1. **A way to get code running inside the client process.** Everything below is about this.
2. **A module that lives in that process** and owns a Luau execution context: hook the VM, find
   `ScriptContext`, expose the standard function surface (`sUNC` / `UNC`).
3. **A front end** — editor, script list, console — talking to the module over a local socket.

Only step 1 is genuinely hard, and only step 1 is about anti-cheat.

See [`docs/01-architecture.md`](docs/01-architecture.md).

---

## What was tried, in order

Each row is a real attempt with the outcome as reported by the code that made it.

| # | technique | outcome |
|---|---|---|
| 1 | `CreateRemoteThread` → `LoadLibraryW` on a running client | thread terminated |
| 2 | `CREATE_SUSPENDED`, repoint main thread at a boot stub | client hangs at 165 MB — the suspended thread is inside the loader, not at the entry point |
| 3 | stage the host image's entry point while suspended | `entry point is not writable` — image is mapped no-write |
| 4 | `CreateRemoteThread` with start address **inside kernel32** (`LoadLibraryW` itself) | thread runs, `LoadLibrary` returns 0 |
| 5 | same call, **signed** `dbghelp.dll` | `0xC000071C` — terminated anyway |
| 6 | manual map: sections, relocations, imports, TLS, `.pdata` registration | works on an ordinary host, killed on the client |
| 7 | fabricate a `TP_DIRECT` and post it to the client's own pool via `NtSetIoCompletion` | post returns 0 — the client survives — but the callback never runs |
| 8 | replace `WebView2Loader.dll` in the client folder with a forwarding proxy, **boot compiled out** | client: "Failed to load library", then `0xC0000005` |

Full detail and reasoning: [`docs/02-injection-primitives.md`](docs/02-injection-primitives.md)
and [`docs/03-hyperion.md`](docs/03-hyperion.md).

---

## The one genuinely interesting primitive

A thread pool executes work without a new thread. Hyperion verifies threads; it does not verify
a work item dequeued by a worker the client created itself. On a live client it was possible to:

1. Duplicate the client's `TpWorkerFactory` and `IoCompletion` handles.
2. Recover the `TPP_POOL` pointer from `NtQueryInformationWorkerFactory(..., 7)`.
3. Match each pool to its own handles (`+0x38` factory, `+0x40` port) so no guessing is involved.
4. Build a `TP_DIRECT` + `TP_TASK` in one page and post its address with `NtSetIoCompletion`.
5. The client's own worker dequeues it and calls `TP_DIRECT.Callback`.

The layout (x64) that survives the worker's unlink:

```
TP_TASK.Callbacks              +0x00
TP_TASK.ListEntry.Flink/Blink  +0x10 / +0x18   (must be self-referential)
IoCompletionInformationList    +0x28 / +0x30   (must be self-referential)
TP_DIRECT.Callback             +0x38
```

Any non-self-referential list entry faults inside `ntdll!TppWorkerThread` when it unlinks after
the callback, and takes the process with it.

Working code: [`src/inject.cpp`](src/inject.cpp) (`RunViaThreadPool`),
proof programs: [`probes/self_iocp.cpp`](probes/self_iocp.cpp),
[`probes/pool_locate.cpp`](probes/pool_locate.cpp),
[`probes/iocp_live.cpp`](probes/iocp_live.cpp).

---

## The UI

The front end is a Win32 + Direct3D 11 + Dear ImGui window, skinned to Rayfield gen2: gradient
header, pill nav rail, bordered card surfaces, accent-driven toggles and sliders. Rayfield is a
Luau library, so the look is implemented directly on the ImGui draw list rather than ported.

See [`docs/05-ui.md`](docs/05-ui.md) and [`src/ui.cpp`](src/ui.cpp).

---

## Offsets

No offsets are hardcoded in this repo. Roblox rewrites them every build; the client's code
section ships encrypted (`.byfron`), so static analysis of the file is not the way in — the offsets
must be recovered from a live process and written back into a header.

See [`docs/04-offsets.md`](docs/04-offsets.md) and [`src/offsets.cpp`](src/offsets.cpp).

---

## Repo layout

```
docs/            the writeups
src/             executor sources (injector, app, UI, offsets)
src/module/      module entry points (AetherStart, crash handler, globals)
src/proxy/       the DLL-proxy attempt and its deploy/revert scripts
volt/            the shipping front end — WPF/Monaco source and built output
probes/          standalone programs that prove each primitive in isolation
evidence/logs/   raw output from the runs described above
tools/           build and offset pipelines
```

## Reading order

| doc | what it covers |
|---|---|
| [01 — Anatomy of an executor](docs/01-architecture.md) | the three parts, and which one is actually hard |
| [02 — Injection primitives](docs/02-injection-primitives.md) | eight techniques, the code shape of each, and where each one dies |
| [03 — Hyperion](docs/03-hyperion.md) | the architecture, the measured matrix, the conclusion |
| [04 — Offsets](docs/04-offsets.md) | why they cannot be hardcoded, and the capture/relocate pipeline |
| [05 — The front end](docs/05-ui.md) | the Rayfield-gen2 skin on ImGui, and the headless driver |
| [06 — The function surface](docs/06-unc.md) | sUNC vs UNC, and what "100%" would have to mean |
| [07 — What worked](docs/07-what-worked.md) | the ledger, plus the traps that cost time |
| [08 — The route that works](docs/08-patched-client.md) | patched-client-copy, and the two-client discipline |
| [09 — Building it](docs/09-build.md) | exact commands, probes, prerequisites |
| [10 — The live engine](docs/10-live-engine-and-terminal.md) | what actually executes, the print-identity fix, the terminal, and three reasons Run needed two presses |

---

## What this repo is not

It is not a working executor against a stock 2026 client, because that does not exist. It is the
map: every route, where each one dies, and the one primitive that gets furthest.

Using any of this against a live Roblox account is a terms-of-service violation and is detected.
That is a factual statement about consequences, not a warning.
