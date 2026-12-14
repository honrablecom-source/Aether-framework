# 07 — What worked, what didn't

A ledger. Every row is something that was built and run, not designed and hoped for.

## Worked

| item | evidence |
|---|---|
| **Front end** — Win32 + D3D11 + ImGui, Rayfield gen2 skin, single window | builds clean; verified by screenshot; `src/ui.cpp` |
| **Module DLL** — full environment, 345 sources, exports `AetherStart` | `AetherModule.dll`, 4,881,408 bytes, links clean (`evidence/logs/module-build.log`) |
| **Manual mapper** — sections, relocations, imports, delay imports, TLS, `.pdata`, module name patch | loads `probes/probe.dll` into `probes/host.exe`, marker file written |
| **Headless driver** — `--spawn` / `--watch` / `--boot` / `--plain`, console attach, log tee, Ctrl+C teardown | `evidence/logs/headless.log`; relaunch loop used for every experiment after it existed |
| **Thread pool execution on a live client** — duplicate the pool handles, recover `TPP_POOL`, post a fabricated `TP_DIRECT` | `NtSetIoCompletion` returns 0, client survives the post (`probes/iocp_live.cpp`) |
| **Pool layout discovery** — match each `TpWorkerFactory` to its own completion port instead of guessing | `probes/pool_locate.cpp`; the `+0x38` / `+0x40` handle pair is the discriminator |
| **Auto offset pipeline** — capture signature, relocate after update, report `missing` / `ambiguous` | `src/offsets.cpp`, `tools/gen-offsets.ps1`, `tools/apply-offsets.ps1` |
| **DLL proxy build, both variants** | `AetherProxy.dll` (5 correct forwarders) and `AetherProxyInert.dll` (`PROXY_INERT`) |
| **Revert path for the proxy** — stock `WebView2Loader.dll` restored, client verified at ~1.35 GB with a window | `src/proxy/revert-proxy.ps1` |
| **Crash handler + exception table registration** for a manually mapped image | `module/entry.cpp`; `.pdata` registered from inside the module, no helper thread |

## Did not work

| item | why | evidence |
|---|---|---|
| Remote thread → `LoadLibraryW` on a stock client | thread terminated on first user-mode return | `0xC000071C` |
| Suspended-process main-thread repoint | thread is inside `LdrpInitialize`, not at the entry point; loader never finishes | client hangs at 165 MB |
| Entry point staging | image mapped no-write | `entry point is not writable` |
| Direct `LoadLibraryW` from a foreign thread | loader refuses; thread itself runs | `LoadLibrary` returns 0 |
| **Signed System32 DLL by the same route** | same termination — the gate is the thread, not the signature | `0xC000071C` on `dbghelp.dll` |
| Manual map against the client | mapper is correct; the stub that starts it is a foreign thread | same as remote thread |
| Pool post → payload execution | post accepted, page's execute permission stripped before dispatch | callback never runs |
| `WebView2Loader.dll` proxy, both variants | substitution refused even with the payload compiled out | "Failed to load library", `0xC0000005` |
| Static offset recovery from the file | code is in a 16 MB `.byfron` section, encrypted at rest; no `.text` | Ghidra import yields noise |
| Lynx UI asset extraction | assets are Brotli-compressed; the 122 KB blob at `0x231E000` is Brotli's static dictionary, not content | needs a CDP attach to the live WebView2 |
| sUNC / UNC conformance | suite runner targets another machine, hardcodes place ID and an expected count of 86 for a ~200-check suite | not run |

## Things that cost time and should not have

Recorded because each one produced a *false* result that looked like a real finding.

| trap | what it looks like | the fix |
|---|---|---|
| `LDR_DATA_TABLE_ENTRY` offsets | module enumeration returns garbage names | `DllBase 0x30`, `BaseDllName 0x58`, `Buffer 0x60` on x64 — verify against `winternl.h`, not a blog |
| comparing a local duplicate handle against the client's | handle numbers happen to match, pool matching silently wrong | store `FactoryCandidate.original` and compare originals |
| `TPP_POOL` stage offsets | work item faults inside `TppWorkerThread` on unlink | stage at `+0x100`, flags at `+0x70` / `+0x74`, size check against page size |
| a helper that only checks `WaitForSingleObject` | logs "`seh:` success" for a thread that died instantly | read `GetExitCodeThread` — the wait only proves it terminated |
| PowerShell 5.1 `[Text.Encoding]::Latin1` | silent `$null`, empty buffers, "nothing found" | `[Text.Encoding]::GetEncoding(28591)` |
| PowerShell 5.1 P/Invoke on x64 | `Add-Type` compiles, calls fail or corrupt | `IntPtr` for size parameters, `CharSet` on `GetModuleHandleW` |
| `SUBSYSTEM:WINDOWS` binary launched from PowerShell | `&` returns immediately, logs read before the process wrote them | `Start-Sleep`, or run the headless mode which attaches a console |
| calling `LoadLibraryW` from a remote thread within ~16 ms of `CreateProcess` | hard deadlock on the loader lock (reproduced on notepad, 8 s timeout) | wait for the loader to release, which is also when anti-tamper arms |

## The net result

Injection into a stock 2026 client: **not achieved, and the evidence says it is not achievable with
the primitives an external injector has.** The measured matrix is in [03](03-hyperion.md).

What the project produced instead:

1. A complete, building executor front end and module.
2. A measured map of every injection primitive and exactly where each one dies.
3. One primitive that gets through the thread check, with its layout documented and its remaining
   obstacle identified precisely.
4. A build and offset pipeline that turns an RE result into a durable artifact.

That is a research result, not a product. Naming it that way is the difference between a repo that
teaches something and a repo that lies.
