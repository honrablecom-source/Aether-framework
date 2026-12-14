#include <windows.h>
#include <string>

// Payload side of the manual-map test: prove execution by touching a file the
// host can see. %TEMP% is the one path both processes resolve identically
// without a compile-time constant.
static std::wstring MarkerPath() {
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetTempPathW(MAX_PATH, dir);
    return std::wstring(dir, n) + L"aether_probe.txt";
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        HANDLE f = CreateFileW(MarkerPath().c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(f, "probe", 5, &written, nullptr);
            CloseHandle(f);
        }
    }
    return TRUE;
}
