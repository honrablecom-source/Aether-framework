# Volt — the shipping front end

WPF + WebView2 + Monaco. Launcher, engine link, terminal, editor, debugger. This is the surface the
operator actually uses; the C++ front end in `../src` is the earlier Dear ImGui attempt.

## What is here

```
src/            complete source
  App.xaml, App.xaml.cs, MainWindow.xaml, MainWindow.xaml.cs, volt.csproj
  Core/         Account, AppSettings, ClientLauncher, ConsoleView, DebuggerWindow,
                DebugScript, Icon, InstanceBridge, RobloxLocator, SourceRepair,
                Theme, UpdateCheck
  Views/        XAML views
  Editor/       index.html — the Monaco host page
  Monaco/       vendored Monaco, copied to the output by the csproj

dist/           built output, net8.0-windows, Release
  volt.exe             apphost
  volt.dll             the application
  volt.deps.json, volt.runtimeconfig.json
  Microsoft.Web.WebView2.*.dll
  runtimes/            native WebView2 loader
  Monaco/, Editor/     editor assets, resolved relative to the exe
  runtime/Module.dll   the engine the launcher injects
```

## Build

```
dotnet build -c Release
```

from `src/`. Output lands in `src/bin/Release/net8.0-windows/`. Requires the .NET 8 SDK and the
WebView2 runtime (installed by the Windows 11 image; the standalone installer is at
`https://go.microsoft.com/fwlink/p/?LinkId=2124703`).

## Run

`dist/volt.exe`. Launch kills any running client, installs the protector swap into the Roblox
version folder, starts it, injects `runtime/Module.dll`, and links to the engine's control port on
`127.0.0.1:6969`. Run sends the active editor buffer; print output returns through the engine log
and streams into the terminal.

State is kept in `%LOCALAPPDATA%\volt`: `settings.json`, `session.json` (open tabs), `account.json`,
`logs\`, `scripts\`, `autoexec\`.

## What is deliberately not published

- `runtime/RobloxPlayerBeta.dll` — the protector-swapped client, 31.35 MB. It is a modified Roblox
  binary; it is not redistributed here. Place your own build of it in `dist/runtime/` beside
  `Module.dll` before launching.
- `runtime/Logs.log` — a captured engine log, contains local paths.

## Known state at the time of this publish

- Engine: Orion's `Module.dll`, built from the sources in `../src`, executing in the patched client.
- UNC: 94.7% (125/132) on the Vyperia suite. Residual failures: `debug.getstack`, `debug.setstack`,
  `getfflagtype`, `Regex.new`. sUNC does not score — it needs its own place, and the join path is
  unresolved.
- Client: the pinned protector build is `0.749.0.7491426` (`version-a6be0dc9d0dd480e`); Roblox now
  serves `0.751.0.7511591`. The 70bb retarget is the open work.
