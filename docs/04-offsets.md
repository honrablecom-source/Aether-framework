# 04 — Offsets: why they cannot be hardcoded, and how to recover them

An executor needs a handful of numbers that describe where things are inside the client's address
space — the address of `ScriptContext`, the base of the Luau VM, the offset from a `Proto` to its
bytecode. None of them are stable. Roblox rebuilds the client, everything moves, and an executor
that shipped yesterday points at the middle of an unrelated function today.

Worse: on this client you cannot recover them by opening the file.

## Why static analysis does not work

Open `RobloxPlayerBeta.dll` from `version-a6be0dc9d0dd480e` in a PE viewer and the section table
looks wrong:

| section | virtual size |
|---|---|
| `.byfron` | 16,035,190 |
| `.text` | absent |

There is no `.text`. The code is inside `.byfron`, and its contents at rest are encrypted — the
decryption happens in-process, at startup, after the integrity checks that this repo spent three
days failing to get through. Ghidra headless import produces a section of high-entropy noise. Every
"disassemble the client" tutorial that works on the executable (`RobloxPlayerBeta.exe` does have a
`.text` at RVA `0x1000`, 106 MB) is describing a different file.

So the offsets must come from **a live process**, after it has decrypted itself.

## The format this repo uses

`module\RBX\client_offsets.hpp` holds `const uintptr_t` values wrapped in a `REBASE(0x...)` macro
that adds the module base. That is a compile-time constant, which means changing an offset means
rebuilding the module — fine for development, unacceptable as an update path.

The auto-getter in [`src/offsets.cpp`](../src/offsets.cpp) closes that gap without giving up
compile-time constants:

```
offsets.json   (next to Aether.exe)
  |
  |  baseline: name -> RVA + byte signature captured from a running client
  v
scan                    read the running client's image, at each baseline RVA,
                        capture 32 bytes, store them in offsets.json
  |
  v
<client update>
  |
  v
relocate                search the new image for each stored signature
  |
  v
typeofit                write the new RVAs into offsets.json
  |
  v
gen-offsets.ps1         regenerate client_offsets.hpp from offsets.json
  |
  v
build-module.ps1        rebuild AetherModule.dll
```

The data types are deliberately boring:

```cpp
struct OffsetEntry {
    std::string name;
    uint32_t rva = 0;
    std::string signature;
    std::string state;   // captured | updated | missing | ambiguous | unverified
};
```

`state` is the important field. When a signature does not resolve uniquely after an update, the
entry is marked `ambiguous` or `missing` rather than being silently pointed at the wrong function.
A wrong offset does not fail loudly — it produces a module that loads, attaches, and then crashes
the client at a random later moment, which is the worst possible failure mode to debug.

`ScanReport` carries the counts so the UI can show them:

```cpp
struct ScanReport {
    bool ok; std::string message; std::string clientVersion;
    int total, captured, updated, missing, ambiguous;
    std::vector<std::string> missingNames;
};
```

## Recovering an offset from scratch

When the signature is lost entirely (Roblox reordered the function, or it inlined), it has to be
found by structure rather than by bytes:

1. **Attach to the live client and dump the module.** `NtQueryInformationProcess` +
   `EnumProcessModules` gives the base; read the image out of the process rather than off disk, so
   you get the decrypted `.byfron`.

2. **Find a landmark with a unique reference.** `ScriptContext` is reachable from a named service
   lookup. `luau_execute` is reachable from the scheduler job that calls it. Search for the
   *reference* (a `lea` whose displacement resolves to the string, or a `mov` of a vtable), not
   for the code.

3. **Confirm the offset by behaviour, not by appearance.** Call it and observe. For a VM pointer,
   that means reading a `Proto` and matching its `bytecode` size against the script you just
   compiled. For a function, hook it and see whether your breakpoint fires when a script runs.

4. **Capture the signature before you move on.** The 32 bytes around the resolved RVA are what
   makes the next client update recoverable in one scan instead of another RE session.

That last step is the whole point of the auto-getter: it converts an RE result into a durable
artifact, so the next update costs a script run and a rebuild instead of an afternoon in Ghidra.

## Status in this repo

- The pipeline (`offsets.cpp`, `offsets.json`, `offsets.seed`, `tools/gen-offsets.ps1`,
  `tools/apply-offsets.ps1`) is complete and builds.
- The seeded values came from the module's `client_offsets.hpp`, which targets a **different
  build** than the one installed here. They are marked `unverified`.
- Nothing in this repo claims a verified offset for `version-a6be0dc9d0dd480e`, because getting
  one requires a live attached client, which requires a working injection, which does not exist for
  a stock client. See [03-hyperion.md](03-hyperion.md).

That dependency is worth stating plainly: **offset recovery is downstream of injection.** You
cannot scan a process you cannot attach to, and you cannot attach to a process whose anti-tamper is
watching for exactly that. The patched-client route in [08](08-patched-client.md) solves both
problems with one edit.
