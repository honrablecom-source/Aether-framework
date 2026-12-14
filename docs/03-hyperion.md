# 03 — Hyperion: what it is, and what was measured

Client tested: `version-a6be0dc9d0dd480e` (`RobloxPlayerBeta.exe` 138 MB,
`RobloxPlayerBeta.dll` 17.5 MB). Every result below is from this machine, this build.

## The architecture

Hyperion installs a **process instrumentation callback**:

```c
NtSetInformationProcess(GetCurrentProcess(), ProcessInstrumentationCallback, &callback, sizeof(callback));
```

Once that is set, every syscall return in the process is routed through `callback` in user mode
before control returns to the caller. The callback receives the syscall number, the arguments, and
`r10` — which holds the origin, i.e. the address the syscall was issued from. It dispatches on
`r10` against a short list of allowed origins, and anything that is not on the list gets verified or
killed:

| origin | what is verified |
|---|---|
| `ntdll!LdrInitializeThunk` | every new thread, before it executes its first instruction |
| `ntdll!KiUserApcDispatcher` | APC-delivered code |
| `ntdll!KiUserExceptionDispatcher` | exceptions, and the page-decrypt path |

Source for the architecture: <https://dx9.uk/posts/wave-roblox-reveral/> — an analysis of the Wave
executor and of Hyperion's own callback. The same writeup documents the companion defence: pages
allocated outside Hyperion's whitelist have `PAGE_EXECUTE_*` stripped, and the exception verifier
refuses to decrypt them.

The consequence for an injector is blunt. A thread created by `CreateRemoteThread` returns to user
mode through `LdrInitializeThunk` with a stack the client does not recognise. It is verified, fails,
and is terminated. It never gets to execute a single instruction of your payload, no matter what
the payload is.

## What was measured

| # | attempt | mechanism | result |
|---|---|---|---|
| 1 | suspended process, repoint main thread | `SetThreadContext` on a `CREATE_SUSPENDED` thread | client hangs at 165 MB — the thread is parked in `LdrpInitialize`, not at the entry point |
| 2 | staged entry point | patch `AddressOfEntryPoint` to jump to a stage | `entry point is not writable` — image mapped no-write |
| 3 | remote thread, private stage | `CreateRemoteThread` → stage page calls `LoadLibraryW` | `0xC000012A` / `0xC000071C`, module never loads |
| 4 | remote thread, direct `LoadLibraryW` | start address **inside kernel32** | thread runs, `LoadLibrary` returns 0 — the load is refused |
| 5 | **signed** System32 DLL, same call | `dbghelp.dll` via `CreateRemoteThread` | `0xC000071C` — **also terminated** |
| 6 | manual map with a valid PE fixup | sections, relocations, imports, TLS, `.pdata` | works on `host.exe`, killed on the client |
| 7 | thread pool post | fabricated `TP_DIRECT` → `NtSetIoCompletion` | post returns 0, client survives, callback never runs |
| 8 | DLL proxy in the client folder | `WebView2Loader.dll` replaced by a forwarder, boot stripped | "Failed to load library", then `0xC0000005` |

### Reading the table

**Row 5 is the load-bearing one.** A validly signed Microsoft DLL, present on every Windows
machine, delivered by the same mechanism, is terminated with the same code as an unsigned module.
So the check that kills the injection is not a signature check on the module. It is the thread.
Every hypothesis of the form "if only the DLL were signed / whitelisted / named like a real
dependency" is answered by that one line.

**Row 7 is the only partial success.** Posting a fabricated work item to the client's own
completion port is accepted — `NtSetIoCompletion` returns 0, the process does not react — because
the thread that runs the callback is a worker the client created itself. What fails is the page: by
the time the worker dequeues the item, the payload page no longer has execute permission. The
primitive works; the storage does not survive.

**Row 8 separates "the proxy is refused" from "my code in the proxy is refused",** by building the
same forwarder with the payload compiled out (`PROXY_INERT`). The inert build fails identically.
The substitution itself is refused.

## Conclusion

On an unmodified client there is no thread, no APC, no image write, and no dependency substitution
that survives. The thread pool post is the only primitive that gets through the thread check, and
the payload page then does not survive the page verifier — which is exactly the problem the public
Wave analysis describes solving with hardware breakpoints and by editing Hyperion's allocation
blacklist.

The evidence from every working executor inspected on this machine is the same: they do not bypass
these checks at runtime. They **remove them from the binary**. The Lynx build, for example, NOPs
5,965 `int 0x29` fastfail sites, patches the auth gates, and removes the signature checks — after
which a plain `CreateRemoteThread` + `LoadLibraryA` works, because there is nothing left to reject
it. See [08-patched-client.md](08-patched-client.md).

## The offsets that stay compile-time

The client hides its code in a 16 MB `.byfron` section that is encrypted at rest, so there is no
static route to offsets either — see [04-offsets.md](04-offsets.md). This means an unmodified
client requires solving two hard problems (runtime bypass, live offset recovery), while a patched
client reduces the first to a file edit and leaves only the second.
