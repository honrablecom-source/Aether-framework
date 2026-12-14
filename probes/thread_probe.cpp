#include <cstdio>
#include <windows.h>
#include <string>
#include <tlhelp32.h>

// Probe: create a thread in the target at an address inside a module the target
// already loaded (kernel32!Sleep). If that thread also dies with
// STATUS_INVALID_THREAD, thread creation itself is policed, not the address.

static uintptr_t RemoteModule(const wchar_t* name, DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    uintptr_t base = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, name) == 0) { base = reinterpret_cast<uintptr_t>(me.modBaseAddr); break; }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return base;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) { printf("usage: thread_probe.exe <pid> <module> [proc]\n"); return 2; }
    const DWORD pid = static_cast<DWORD>(_wtoi(argv[1]));
    const std::wstring module = argv[2];
    const char* proc = argc >= 4 ? "Sleep" : "Sleep";

    HANDLE hp = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                            PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
    if (!hp) { printf("OpenProcess failed (%lu)\n", GetLastError()); return 3; }

    HMODULE local = GetModuleHandleW(module.c_str());
    if (!local) { printf("module not loaded locally\n"); return 3; }
    FARPROC fn = GetProcAddress(local, proc);
    if (!fn) { printf("proc not found\n"); return 3; }

    const uintptr_t offset = reinterpret_cast<uintptr_t>(fn) - reinterpret_cast<uintptr_t>(local);
    const uintptr_t remoteBase = RemoteModule(module.c_str(), pid);
    if (!remoteBase) { printf("module not loaded in target\n"); return 3; }
    const uintptr_t remoteFn = remoteBase + offset;
    printf("module base local=0x%llX remote=0x%llX fn=0x%llX\n",
           (unsigned long long)reinterpret_cast<uintptr_t>(local),
           (unsigned long long)remoteBase, (unsigned long long)remoteFn);

    HANDLE t = CreateRemoteThread(hp, nullptr, 0,
                                  reinterpret_cast<LPTHREAD_START_ROUTINE>(remoteFn),
                                  reinterpret_cast<LPVOID>(static_cast<uintptr_t>(2000)), 0, nullptr);
    if (!t) { printf("CreateRemoteThread failed (%lu)\n", GetLastError()); return 3; }

    const DWORD wait = WaitForSingleObject(t, 8000);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    printf("wait=%lu exit=0x%08lX\n", wait, code);
    CloseHandle(t);
    CloseHandle(hp);
    return 0;
}
