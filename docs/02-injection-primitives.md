# 02 — Injection primitives, and why each one dies

Every technique here was implemented and run against `version-a6be0dc9d0dd480e` on a live
machine. The code is in [`src/inject.cpp`](../src/inject.cpp). This document is the reasoning;
the measurements are in [03-hyperion.md](03-hyperion.md).

## The two halves of an injection

```c
// half one: bytes into memory. Almost always succeeds.
void* stage = VirtualAllocEx(hp, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
WriteProcessMemory(hp, stage, payload, size, nullptr);

// half two: make the CPU execute them. This is where the anti-cheat lives.
CreateRemoteThread(hp, nullptr, 0, (LPTHREAD_START_ROUTINE)stage, nullptr, 0, nullptr);
```

If half two fails, the failure looks like some flavour of "the module did not load" and people
spend weeks on half one. Do not do that. Attach a debugger to the client and read the thread exit
code — it tells you which half failed in one line.

| exit code | name | meaning |
|---|---|---|
| `0xC000071C` | `STATUS_INVALID_THREAD` | the thread was terminated by the anti-cheat, not by you |
| `0xC000012A` | `STATUS_THREAD_NOT_IN_PROCESS` | the thread was reaped before it ran |
| `0xC0000005` | `STATUS_ACCESS_VIOLATION` | your stage ran and faulted — usually a bad PE fixup |
| `0xC0000409` | `STATUS_STACK_BUFFER_OVERRUN` | fastfail (`int 0x29`), deliberate kill |

## Primitive 1 — remote thread into a private stage

```c
// stage: a hand-written stub that calls LoadLibraryW(dllPath)
void* stub = VirtualAllocEx(hp, nullptr, 0x1000, MEM_COMMIT|MEM_RESERVE, PAGE_EXECUTE_READWRITE);
WriteProcessMemory(hp, stub, BuildLoadLibraryStub(pathInRemote, &LoadLibraryW/*resolved*/), n, nullptr);
HANDLE t = CreateRemoteThread(hp, nullptr, 0, stub, nullptr, 0, nullptr);
WaitForSingleObject(t, 8000);
GetExitCodeThread(t, &code);   // 0xC000071C
```

The stub is correct — it resolves `kernel32!LoadLibraryW` per architecture and calls it with a
`UNICODE_STRING`-safe wide path. It never executes. The thread is killed on its first return to
user mode, because Hyperion verifies the origin of every syscall return and a freshly created
thread's origin is `LdrInitializeThunk` with a stack that is not the client's.

## Primitive 2 — repoint the main thread of a suspended process

The oldest trick there is: `CreateProcess(CREATE_SUSPENDED)`, `GetThreadContext`, set `Rip` to
your stub, `SetThreadContext`, `ResumeThread`. No new thread appears, so a check that only
watches thread creation should miss it.

It fails for a reason that is not about anti-cheat at all.

A `CREATE_SUSPENDED` process's main thread is parked **inside `LdrpInitialize`**, partway through
mapping and initialising the image and its imports — not at `AddressOfEntryPoint`. Suspending it
and moving `Rip` throws away the loader's own state. The client hangs at a fixed memory footprint
(165 MB measured here) with no window, forever, because the loader will never finish.

The correct version of this trick waits for the loader to reach the entry point, which means
waiting past the point where Hyperion has already installed its callback. There is no window
between "the loader can run your stub" and "Hyperion is watching" on this client.

## Primitive 3 — stage the entry point

Instead of moving a thread, move the target: read `IMAGE_OPTIONAL_HEADER.AddressOfEntryPoint`,
write a jump to your stage over the first bytes of the entry point, let the loader jump to it.

```
VirtualProtectEx(hp, base + entryPoint, 16, PAGE_EXECUTE_READWRITE, &old);  // fails
```

`entry point is not writable`. The image is mapped no-write, and `VirtualProtectEx` on a section
of a signed, protected image is refused, not silently downgraded. This is not a permissions bug —
the mapping is deliberate.

## Primitive 4 — call `LoadLibraryW` directly, no stub

If a private stub page is the problem, use code that is already in the client: start the thread at
the address of `kernel32!LoadLibraryW` itself, with the DLL path as the argument.

```c
HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
FARPROC load = GetProcAddress(k32, "LoadLibraryW");
HANDLE t = CreateRemoteThread(hp, nullptr, 0, (LPTHREAD_START_ROUTINE)load, remotePath, 0, nullptr);
```

The thread runs. `LoadLibraryW` returns **0**. That is the loader refusing to map a module into a
process whose instrumentation callback rejected the thread it was called from, and it is the most
useful single result in this repo — see the signature test next.

## Primitive 5 — signed DLL, same call

The natural next hypothesis: the module gets refused because it is unsigned. Remove the variable.

```c
LoadModuleEx(pid, L"C:\\Windows\\System32\\dbghelp.dll", log, /*callStart=*/false);
```

`dbghelp.dll` is signed by Microsoft, present on every machine, and loaded by half of Windows.
Thread exit code: `0xC000071C`. Terminated exactly like the unsigned module.

**This is the measurement that ends the argument.** The gate is not the module's signature. It is
the thread. Any thread created from outside the client dies before it can call anything, whatever
it was going to call.

## Primitive 6 — manual map

Full manual mapper, ~800 lines: parse PE headers, map sections at a chosen base with
`NtAllocateVirtualMemory`, apply base relocations, resolve imports (including delay imports),
run TLS callbacks, register `.pdata` so C++ exceptions unwind, patch `LdrpModuleFileName` so the
module has a name in the loader list, then call the entry point.

On an ordinary host process (`probes/host.exe`) it works, and `probes/probe.dll` writes its marker
file. On the client it dies at the same point as everything else, because the stub that starts it
is a foreign thread.

The mapper is still in the repo because it is the load path that will be used once the checks are
removed from a patched client copy — at which point the *simpler* `LoadLibraryW` path works and the
mapper is only needed if you want to stay off the loader list.

## Primitive 7 — thread pool (`NtSetIoCompletion`)

The one primitive that gets past the thread check, because it creates no thread. A thread pool
worker is a thread the client made itself, decades ago, and Hyperion has no reason to look at it.

The shape:

```c
DuplicateHandle(client, clientFactory, self, &localFactory, ...);   // TpWorkerFactory
DuplicateHandle(client, clientPort,    self, &localPort,    ...);   // IoCompletion

// which pool does this factory belong to? ask the kernel:
WORKER_FACTORY_BASIC_INFORMATION info;
NtQueryInformationWorkerFactory(localFactory, WorkerFactoryBasicInformation /*7*/, &info, ...);
TPP_POOL* pool = (TPP_POOL*)info.StartRoutine;   // +0x28 in the struct
```

Then build a `TP_DIRECT` + `TP_TASK` in a page inside the client, with the exact list layout the
worker expects, and post its address:

```c
NtSetIoCompletion(localPort, taskAddress, 0, 0, 0);
```

The worker dequeues it, calls `TP_DIRECT.Callback`, and unlinks the list entries afterwards. The
layout that survives the unlink (x64):

```
TP_TASK.Callbacks             +0x00
TP_TASK.ListEntry.Flink       +0x10    (must point at itself)
TP_TASK.ListEntry.Blink       +0x18    (must point at itself)
IoCompletionInformationList   +0x28 / +0x30   (same)
TP_DIRECT.Callback            +0x38
```

A list entry that is not self-referential faults inside `ntdll!TppWorkerThread` on unlink and takes
the process with it. That was discovered the hard way, three times, before the layout was right.

**Result on a live client:** the post returns 0, the client survives the post, and the callback
does not run. The work item is accepted; the page it lives on is not executable by the time the
worker gets there. Hyperion's page verifier strips `PAGE_EXECUTE_*` from allocations that are not
on its whitelist, and re-stripped the page between the post and the dispatch.

Proof programs, each runnable on its own process: [`probes/self_iocp.cpp`](../probes/self_iocp.cpp)
(the layout against the *current* process), [`probes/pool_locate.cpp`](../probes/pool_locate.cpp)
(finding the pool through the duplicated handles), [`probes/iocp_live.cpp`](../probes/iocp_live.cpp)
(the full attempt against the client).

This is the frontier. It is where a real bypass would be built, and it needs two things this repo
does not have: a hardware-breakpoint handler that catches the page-protect syscall and restores
execute permission, and an edit to Hyperion's own allocation whitelist inside the client's
encrypted `.byfron` section.

## Primitive 8 — DLL proxy in the client folder

The client's `version-<hash>` folder is user-writable and contains `WebView2Loader.dll`, which the
client loads at startup. Replace it with a DLL that forwards all five of its exports
(`CompareBrowserVersions`, `CreateCoreWebView2Environment`,
`CreateCoreWebView2EnvironmentWithOptions`,
`GetAvailableCoreWebView2BrowserVersionString`,
`GetAvailableCoreWebView2BrowserVersionStringWithOptions`) and does your work on the side.

This was built both ways — with the boot thread compiled in, and with it stripped to a pure
forwarder (`AetherProxyInert.dll`, `PROXY_INERT` in [`src/proxy/proxy.cpp`](../src/proxy/proxy.cpp))
— to separate "the proxy is refused" from "the payload is refused".

| build | result |
|---|---|
| forwarder + boot thread | client reports a load failure, then crashes `0xC0000005` |
| **forwarder only, boot compiled out** | client reports a load failure, then crashes `0xC0000005` |

Identical. The forwarder itself is refused, so the payload is not the variable. The client does not
accept a substituted dependency, presumably because it validates the module it is about to load
against something other than the file on disk.

The proxy was reverted afterwards and the stock `WebView2Loader.dll` (166,000 bytes) restored; the
client was verified launching normally at ~1.35 GB with a window. Deploy and revert scripts are in
[`src/proxy/`](../src/proxy/) — **do not ship the proxy**, it is a documented dead end, and running
it leaves the client broken until the original file is put back.

## Summary

```
private RWX stage + remote thread       -> 0xC000071C
suspended thread repoint                -> client hangs inside the loader
entry point staging                     -> image is mapped no-write
direct LoadLibraryW from remote thread  -> returns 0
signed System32 DLL, same call          -> 0xC000071C
manual map                              -> same as remote thread, once the stub runs
thread pool post                        -> accepted, page stripped, callback never runs
DLL proxy (5 forwarders)                -> client refuses the module, then faults
```

Eight primitives. Seven are dead on arrival for reasons that are measured, not assumed. The eighth
is a starting point.
