# 08 — The route that does work: a patched client copy

The measured conclusion in [03](03-hyperion.md) is that the stock client cannot be injected into.
Every working executor examined on this machine reaches the same conclusion the same way: it does
not bypass Hyperion at runtime, it **removes Hyperion from the binary**.

This document describes that route from first principles. It does not ship a patcher, and it does
not ship a patched client — the technique is described so the reader understands where the wall
actually is, not so that it can be reproduced in ten minutes against a live account.

## Why this is not a bypass

A bypass defeats a check while leaving the check in place. A patched client deletes the check, so the
executor is no longer fighting anything: it is running against a client that has no integrity
verification, no fastfail sites, and no instrumentation callback.

The consequence is that the patched client is a different program from the one Roblox ships. It is
not signed, it will not pass the platform's own checks, and it is the reason every public executor
distributes a launcher that keeps its patched build in a folder separate from the real install.
**Keeping the stock installation untouched is not politeness, it is the difference between a broken
experiment and a broken machine.**

## What the patch set looks like

From the Lynx build's own map (a patched-client executor, offsets for
`version-70bb79661b974de9` — a *different* build than the one measured here, so the absolute values
do not transfer):

| class of patch | scale | purpose |
|---|---|---|
| `int 0x29` fastfail sites → `nop` | 5,965 sites | removes the deliberate-death path Hyperion uses on verification failure |
| instrumentation callback install | one call site, patched out | no `NtSetInformationProcess(ProcessInstrumentationCallback)` means no syscall-return verification at all |
| page-protect / whitelist logic | one verifier, patched to return | allocations keep their execute permission |
| auth handshake in the launcher path | several gates | lets the client start without the platform auth the launcher normally performs |
| integrity self-check | checksum comparisons | without this, every patch above is detected and the client kills itself |

The first three are why injection works afterwards. The last one is why patching is an iterative
process rather than a list of offsets: remove a check, discover the next one, repeat. It took the
Lynx author 5,965 sites to reach a stable state — that number is the scope of the project.

## What it changes downstream

Once the checks are gone, the injection problem collapses to the trivial case:

```c
CreateProcessW(patchedExe, ..., CREATE_SUSPENDED, ...);
// wait for the loader to release (the 16 ms deadlock in 07/02 is real)
ResumeThread(hThread);
WaitForInputIdle(pi.hProcess, 10000);
HANDLE t = CreateRemoteThread(pi.hProcess, ..., (LPTHREAD_START_ROUTINE)LoadLibraryW, remotePath, ...);
```

That is the path this repo already implements — `InjectFromDisk` in
[`src/inject.cpp`](../src/inject.cpp) — and it is the path that fails on a stock client and succeeds
on a patched one. `Aether.exe --watch` drives it and relaunches the patched client when it closes.

## The two-client discipline

The working layout, and the reason the machine in this repo still has a functioning Roblox:

```
%LOCALAPPDATA%\Roblox\Versions\version-a6be0dc9d0dd480e\   <-- stock, untouched, for normal play
%LOCALAPPDATA%\Aether\Client\                              <-- patched copy, for the executor
```

Rules that were learned by breaking things:

1. **Never patch in place.** Copy the version folder, patch the copy. Renaming files inside the
   stock folder (`WebView2Loader_orig.dll`) leaves the client broken the moment anything goes wrong
   and takes a manual restore to fix.
2. **Never substitute a signed dependency for a proxy.** This repo tried it with the payload
   compiled out, twice; the client refuses the module either way and then faults. See
   [02, primitive 8](02-injection-primitives.md).
3. **Keep a restore path that does not depend on your own tooling.** A copy of the original folder
   is the only restore path that survives the tooling being the thing that broke.
4. **Verify the stock client still launches** after every experiment. A file left renamed in there
   turns "the experiment failed" into "Roblox does not work", and the second one is the only
   failure in this project that actually matters.

## What this repo does with the technique

Nothing automated. The proxy tooling in [`src/proxy/`](../src/proxy/) is the negative result, kept
with its revert script because deleting a failed experiment is how the next person repeats it.

The decision recorded here is: if this project continued, it would continue **on a copied client
with the patch map applied**, not on a runtime bypass. The runtime route needs a hardware-breakpoint
page-decrypt handler and an edit to Hyperion's own allocation whitelist inside an encrypted section
— a dedicated RE project, months of work, and a moving target every six weeks. The patched route is
a file edit and a rebuild.

## The cost, stated once

A patched client is detectable, and using one against a live account violates the platform's terms
of service in a way that is enforced. That is a fact about consequences. This repo's contribution is
the map, not the patch: eight primitives, where each one dies, and the one that gets furthest.
