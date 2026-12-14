#include "../src/inject.h"
#include "../src/executor.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <windows.h>

static bool ProbeEventually(int milliseconds, const char* exec) {
    bool up = false;
    const int steps = milliseconds / 500;
    for (int i = 0; i < steps && !up; ++i) {
        Sleep(500);
        up = ProbePort(6969);
        if (up) printf("port6969=1 after %d ms\n", (i + 1) * 500);
    }
    if (!up) { printf("port6969=0\n"); return false; }

    if (exec) {
        std::string error;
        const bool sent = ExecLua(6969, exec, error);
        printf("exec=%d error=%s\n", sent ? 1 : 0, error.c_str());
    }
    return true;
}

// Spawn the target suspended, map into it before its own startup code runs, then
// resume. Anti-tamper that validates threads and images at init never sees a
// foreign thread, because none exists until the process starts working.
static int SpawnAndMap(const wchar_t* exe, const wchar_t* dll, const char* exec) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::wstring cmd = L"\"";
    cmd += exe;
    cmd += L"\"";
    std::wstring mutableCmd = cmd;

    if (!CreateProcessW(exe, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        printf("CreateProcess failed (%lu)\n", GetLastError());
        return 3;
    }
    printf("pid=%lu (suspended)\n", pi.dwProcessId);

    InjectResult result = ManualMap(pi.dwProcessId, dll,
                                    [](const std::string& text) { printf("[map] %s\n", text.c_str()); },
                                    pi.hThread);
    printf("ok=%d base=0x%llX message=%s\n", result.ok ? 1 : 0,
           static_cast<unsigned long long>(result.base), result.message.c_str());

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    const bool up = ProbeEventually(30000, exec);
    const bool alive = WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT;
    printf("process %s\n", alive ? "alive" : "exited");
    CloseHandle(pi.hProcess);
    return (result.ok && up) ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc >= 2 && std::wstring(argv[1]) == L"--spawn") {
        if (argc < 4) { printf("usage: inject_live.exe --spawn <exe> <dll> [lua]\n"); return 2; }
        const char* lua = argc >= 5 ? "print(\"aether-ok\")" : nullptr;
        return SpawnAndMap(argv[2], argv[3], lua);
    }

    if (argc < 3) { printf("usage: inject_live.exe <exe-name> <dll>\n       inject_live.exe --spawn <exe-path> <dll>\n"); return 2; }
    DWORD pid = FindPid(argv[1]);
    if (!pid) { printf("target not running\n"); return 2; }
    printf("pid=%lu\n", pid);

    InjectResult result = ManualMap(pid, argv[2],
                                    [](const std::string& text) { printf("[map] %s\n", text.c_str()); });
    printf("ok=%d base=0x%llX message=%s\n", result.ok ? 1 : 0,
           static_cast<unsigned long long>(result.base), result.message.c_str());

    ProbeEventually(12000, "print(\"aether-ok\")");
    return result.ok ? 0 : 1;
}
