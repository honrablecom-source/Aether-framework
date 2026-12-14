// Brute-forces the buffer shape NtQueryInformationProcess wants for
// ProcessMitigationPolicy on this Windows build, then reports the target's
// signature (ACG) policy - the one that blocks thread starts.
#include <cstdio>
#include <cstring>
#include <windows.h>
#include <tlhelp32.h>

using NtQip = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static DWORD FindPid(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, name) == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

int wmain(int argc, wchar_t** argv) {
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = 0;
    if (target[0] >= L'0' && target[0] <= L'9') pid = static_cast<DWORD>(wcstoul(target, nullptr, 0));
    else pid = FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    auto ntQip = reinterpret_cast<NtQip>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                        "NtQueryInformationProcess"));
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) hp = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) { printf("open failed %lu\n", GetLastError()); return 3; }
    printf("pid=%lu\n", static_cast<unsigned long>(pid));

    // Class 52 takes the policy selector in the buffer and writes the policy
    // structure back over it; the accepted length is build-specific.
    for (ULONG length = 4; length <= 24; length += 4) {
        unsigned char buffer[24]{};
        ULONG policy = 8;                       // ProcessSignaturePolicy
        memcpy(buffer, &policy, sizeof(policy));
        ULONG returned = 0;
        LONG status = ntQip(hp, 52, buffer, length, &returned);
        unsigned long long raw = 0;
        memcpy(&raw, buffer, length < 8 ? length : 8);
        printf("  len=%2lu status=0x%08lX returned=%lu data=0x%016llX\n",
               static_cast<unsigned long>(length), static_cast<unsigned long>(status),
               static_cast<unsigned long>(returned), raw);
    }
    CloseHandle(hp);
    return 0;
}
