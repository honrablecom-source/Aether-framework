# 09 — Building it

## Prerequisites

| requirement | why | how to check |
|---|---|---|
| Windows 10/11 x64 | the whole project is Win32 + D3D11 | — |
| Visual Studio 2022 Build Tools, C++ workload | `cl.exe`, `link.exe`, `vcvars64.bat` | `dir "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"` |
| PowerShell 5.1 | the module and offset scripts | present by default |
| Python 3.8+ | only for the `probes/*.py` PE helpers | `python --version` |
| 7-Zip | packaging only | `"C:\Program Files\7-Zip\7z.exe"` |

No CMake, no git, no Node, no Bun. The two builds are a `cl` invocation and a `link` response file.

## The front end

```bat
build.bat
```

Compiles `src\*.cpp` plus vendored ImGui and TextEditor, links `Aether.exe` as
`/SUBSYSTEM:WINDOWS`.

```bat
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /wd4996 ^
   /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
   /I vendor\imgui /I vendor\imgui\backends /I vendor\texteditor /I vendor\nlohmann /I src ^
   src\main.cpp src\app.cpp src\ui.cpp src\inject.cpp src\executor.cpp src\offsets.cpp ^
   vendor\texteditor\TextEditor.cpp ^
   vendor\imgui\imgui.cpp vendor\imgui\imgui_draw.cpp ^
   vendor\imgui\imgui_tables.cpp vendor\imgui\imgui_widgets.cpp ^
   vendor\imgui\backends\imgui_impl_win32.cpp vendor\imgui\backends\imgui_impl_dx11.cpp ^
   /Fe:Aether.exe /link /SUBSYSTEM:WINDOWS ^
   user32.lib gdi32.lib d3d11.lib d3dcompiler.lib dxgi.lib ws2_32.lib psapi.lib ^
   shell32.lib comdlg32.lib ole32.lib dwmapi.lib shcore.lib imm32.lib advapi32.lib version.lib
```

`/MT` is deliberate: the binary has to run on a machine that has no VC++ redistributable, because
it is going to be dropped next to a game client by a launcher.

## The module

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-module.ps1
```

That script generates a `sources.rsp` from the module tree and drives `cl` through it — the module
is 345 files and a command line will not hold it. Output is `AetherModule.dll`, which must export
`AetherStart`.

The module has third-party dependencies that are **not in this repo**:

- the Luau VM (compiler + bytecode + VM),
- mbedTLS and Zstd, built by `tools\build-mbedtls.ps1` and `tools\build-zstd.ps1` from source trees
  under `_deps\`.

The repo ships the module's own entry points (`entry.cpp`, `CrashHandler.hpp`, `globals.h`,
`roblox.h`) and the environment layer's structure, not the third-party trees. Anyone rebuilding it
needs those sources; they are not redistributed here because their licences are not mine to pass on.

## The proxy (negative result, builds clean, do not install)

```bat
build-proxy.bat          :: AetherProxy.dll      — forwarders + boot thread
build-proxy.bat inert    :: AetherProxyInert.dll — forwarders only, /DPROXY_INERT
```

## Probes

Each probe is a standalone program and is built on its own, because they are meant to be run in
isolation and read one at a time:

```bat
cl /nologo /std:c++20 /EHsc /O2 /MT probes\self_iocp.cpp /link ntdll.lib
cl /nologo /std:c++20 /EHsc /O2 /MT probes\pool_locate.cpp /link ntdll.lib psapi.lib
cl /nologo /std:c++20 /EHsc /O2 /MT probes\iocp_live.cpp /link ntdll.lib psapi.lib
```

| probe | what it proves | run it against |
|---|---|---|
| `self_iocp.cpp` | the `TP_DIRECT` / `TP_TASK` layout survives the worker's unlink | its own process |
| `pool_locate.cpp` | a pool can be matched to its own factory and port without guessing | any multi-threaded process |
| `iocp_live.cpp` | the full post against a live client | the client |
| `host.cpp` | a benign host for the manual mapper | — |
| `probe.cpp` / `probe.dll` | the manually mapped payload; writes a marker file | `host.exe` |
| `inject_live.cpp` | the mapper against a live client, with logging | the client |
| `prot_probe.cpp`, `thread_probe.cpp`, `wf_probe.cpp`, `mit_probe.cpp` | page-protection, thread-origin, worker-factory, and mitigation state, read from the target | the client |
| `pool_find.cpp`, `pool_scan.cpp` | enumerating pools and their candidate work items | any process |

Run the pool probes against your **own** process first. A wrong list entry does not return an error;
it faults inside `ntdll` and takes the process with it, and debugging that from the client's crash
dump is much harder than debugging it from a throwaway console application.

## Headless operation

```
Aether.exe --spawn  --dll AetherModule.dll --exe <client.exe>
Aether.exe --watch  --dll AetherModule.dll --exe <client.exe>
Aether.exe --boot   --dll AetherModule.dll --exe <client.exe>
Aether.exe --plain  --dll AetherModule.dll --exe <client.exe>
```

`--watch` is the one to use for experiments: it relaunches the client after each attempt and never
needs a manual restart. Output is teed to `%TEMP%\Aether\headless.log` so the run can be read after
the window has gone.

As a `SUBSYSTEM:WINDOWS` binary it attaches to the calling console; from PowerShell, `&` returns
immediately, so either wait explicitly or read the log file.

## Repo layout

```
docs/                the writeups, in reading order
src/                 executor sources: main, app, ui, inject, executor, offsets
src/module/          module entry points (AetherStart, crash handler, globals)
src/proxy/           the DLL-proxy attempt + deploy/revert scripts
probes/              standalone programs, one per primitive
evidence/logs/       raw output from the runs cited in the docs
tools/               build and offset pipelines
```

Reading order: [01](01-architecture.md) → [02](02-injection-primitives.md) → [03](03-hyperion.md) →
[07](07-what-worked.md) for the results, then 04–06 for the parts that never got to run against a
client in this environment.
