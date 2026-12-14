#pragma once
#include <windows.h>
#include <string>
#include <functional>

struct InjectResult {
    bool ok = false;
    uintptr_t base = 0;
    std::string message;
};

using LogFn = std::function<void(const std::string&)>;

DWORD FindPid(const std::wstring& exeName);

// suspendedThread: when the target was created suspended, pass its main thread
// handle and the module is booted at the host image's entry point, which the
// loader reaches only after every DLL is initialised. No remote thread is
// created. hostExe must name the executable being started, because its entry
// point is what gets staged.
//
// allowHijack: permits the last-resort path that repoints an existing thread.
// Off by default, because on a target with anti-tamper that path takes the
// process down with it - a failed injection should report, not escalate.
InjectResult ManualMap(DWORD pid, const std::wstring& dllPath, const LogFn& log,
                       HANDLE suspendedThread = nullptr, const std::wstring& hostExe = {},
                       bool allowHijack = false);

// Loads the module through the target's own loader and starts it, for targets
// whose image cannot be written (packed or protected clients). The module must
// export AetherStart, which is invoked on the loading thread. This writes
// nothing into any already-mapped image, which is why it survives a client that
// seals its own sections.
InjectResult LoadModule(DWORD pid, const std::wstring& dllPath, const LogFn& log);

// Same, with control over whether the module's AetherStart export is invoked.
// callStart = false loads and nothing else, which is what a marker DLL needs.
InjectResult LoadModuleEx(DWORD pid, const std::wstring& dllPath, const LogFn& log, bool callStart);
