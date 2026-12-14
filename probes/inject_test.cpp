#include "../src/inject.h"
#include <cstdio>
#include <windows.h>

// The marker lives in %TEMP% because the injected process writes it, and the
// host must be able to read it back from a path neither of them has to agree on
// at compile time.
static std::wstring MarkerPath() {
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetTempPathW(MAX_PATH, dir);
    return std::wstring(dir, n) + L"aether_probe.txt";
}

static bool MarkerExists() {
    return GetFileAttributesW(MarkerPath().c_str()) != INVALID_FILE_ATTRIBUTES;
}

int wmain() {
    DeleteFileW(MarkerPath().c_str());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    wchar_t cmd[] = L"notepad.exe";
    if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        printf("createprocess failed: %lu\n", GetLastError());
        return 2;
    }
    Sleep(1500);

    InjectResult result = ManualMap(pi.dwProcessId, L"probe.dll",
                                    [](const std::string& text) { printf("[map] %s\n", text.c_str()); });
    Sleep(700);

    printf("ok=%d base=0x%llX message=%s\n", result.ok ? 1 : 0,
           static_cast<unsigned long long>(result.base), result.message.c_str());
    printf("marker=%d\n", MarkerExists() ? 1 : 0);

    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (result.ok && MarkerExists()) ? 0 : 1;
}
