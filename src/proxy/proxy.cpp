// WebView2Loader proxy.
//
// Ships as WebView2Loader.dll inside the client's version folder, next to the
// renamed original. The client loads this module through its own loader at
// startup like any other dependency: file-backed, in the module list, no remote
// thread, no executable allocation, nothing for the client's anti-tamper to key
// on. Every export forwards to the original, so WebView2 initialisation behaves
// exactly as before; the boot happens on a thread we own from inside the process.
//
// PROXY_INERT builds the forwarder without the boot, which is how the two halves
// are told apart: a client that survives an inert proxy is rejecting the boot,
// not the replacement.
#include <windows.h>
#include <stdio.h>

#pragma comment(linker, "/export:CompareBrowserVersions=WebView2Loader_orig.CompareBrowserVersions")
#pragma comment(linker, "/export:CreateCoreWebView2Environment=WebView2Loader_orig.CreateCoreWebView2Environment")
#pragma comment(linker, "/export:CreateCoreWebView2EnvironmentWithOptions=WebView2Loader_orig.CreateCoreWebView2EnvironmentWithOptions")
#pragma comment(linker, "/export:GetAvailableCoreWebView2BrowserVersionString=WebView2Loader_orig.GetAvailableCoreWebView2BrowserVersionString")
#pragma comment(linker, "/export:GetAvailableCoreWebView2BrowserVersionStringWithOptions=WebView2Loader_orig.GetAvailableCoreWebView2BrowserVersionStringWithOptions")

namespace {

// Same location the module itself uses, so the proxy and the module agree on
// where Workspace, Scripts and AutoExecute live.
bool AetherRoot(wchar_t* out, size_t chars) {
    wchar_t local[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    return swprintf_s(out, chars, L"%s\\Aether", local) > 0;
}

// The proxy cannot report through the host's channels, and a silent failure here
// looks identical to the client never loading the DLL at all.
void ProxyTrace(const char* tag) {
    wchar_t root[MAX_PATH]{};
    if (!AetherRoot(root, MAX_PATH)) return;

    wchar_t path[MAX_PATH]{};
    if (swprintf_s(path, L"%s\\Aether\\proxy.log", root) <= 0) return;

    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, tag, static_cast<DWORD>(lstrlenA(tag)), &written, nullptr);
    WriteFile(file, "\r\n", 2, &written, nullptr);
    CloseHandle(file);
}

DWORD WINAPI Boot(LPVOID) {
    ProxyTrace("boot entered");

    wchar_t root[MAX_PATH]{};
    if (!AetherRoot(root, MAX_PATH)) { ProxyTrace("boot: no LOCALAPPDATA"); return 0; }

    wchar_t module[MAX_PATH]{};
    if (swprintf_s(module, L"%s\\AetherModule.dll", root) <= 0) return 0;

    for (int attempt = 0; attempt < 100; ++attempt) {
        HMODULE loaded = LoadLibraryW(module);
        if (loaded) {
            ProxyTrace("module loaded");
            using StartFn = DWORD(WINAPI*)(LPVOID);
            auto start = reinterpret_cast<StartFn>(GetProcAddress(loaded, "AetherStart"));
            if (!start) { ProxyTrace("no AetherStart export"); return 0; }
            ProxyTrace("calling AetherStart");
            start(loaded);
            ProxyTrace("AetherStart returned");
            return 0;
        }
        // The module lives outside this process's folder, so a share or AV lock
        // during the first moment of boot is a retry, not a failure.
        Sleep(50);
    }
    ProxyTrace("module never loaded");
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        ProxyTrace("attached");
#ifdef PROXY_INERT
        ProxyTrace("inert build: boot skipped");
#else
        // DllMain runs under the loader lock. The thread is created here only so
        // it cannot be re-entered by our own LoadLibrary; it blocks on the lock
        // and proceeds once the client's initialisation releases it.
        HANDLE thread = CreateThread(nullptr, 0, Boot, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
#endif
    }
    return TRUE;
}
