// Locates a process's thread-pool completion port deterministically.
//
// Measured layout (own process, ntdll 10.0.26100):
//   TPP_POOL + 0x38 = worker-factory handle
//   TPP_POOL + 0x40 = IoCompletion handle
// and NtQueryInformationWorkerFactory class 7 returns TPP_POOL as
// StartParameter. So each factory hands us its pool pointer, and the pool
// hands us the port handle. No memory scanning, no handle guessing.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>

using NtQsi = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
using NtDup = LONG(NTAPI*)(HANDLE, HANDLE, HANDLE, PHANDLE, ULONG, ULONG, ULONG);
using NtQo = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtQiw = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

struct FactoryInfo {
    LARGE_INTEGER Timeout, RetryTimeout, IdleTimeout;
    BOOLEAN Paused, TimerSet, QueuedToExWorker, MayCreate, CreateInProgress, InsertedIntoQueue, Shutdown;
    ULONG BindingCount, ThreadMinimum, ThreadMaximum, PendingWorkerCount, WaitingWorkerCount,
          TotalWorkerCount, ReleaseCount;
    LONGLONG InfiniteWaitGoal;
    PVOID StartRoutine, StartParameter;
    HANDLE ProcessId;
    SIZE_T StackReserve, StackCommit;
    LONG LastThreadCreationStatus;
};

struct ObjTypeInfo {
    struct { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } TypeName;
    ULONG rest[28];
};

struct SysEntry {
    PVOID Object; ULONG_PTR Pid; ULONG_PTR Handle; ULONG Access;
    USHORT BackTrace; USHORT TypeIndex; ULONG Attributes; ULONG Reserved;
};

struct SysSnap { ULONG_PTR Count; ULONG_PTR Reserved; SysEntry Entries[1]; };

static DWORD FindPid(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do { if (_wcsicmp(pe.szExeFile, name) == 0) { pid = pe.th32ProcessID; break; } }
        while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static std::wstring ObjectType(HANDLE handle) {
    auto qo = (NtQo)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject");
    unsigned char buffer[0x400]{};
    ULONG returned = 0;
    if (!qo || qo(handle, 2, buffer, sizeof(buffer), &returned) < 0) return L"";
    auto* ti = (ObjTypeInfo*)buffer;
    return std::wstring(ti->TypeName.Buffer, ti->TypeName.Length / sizeof(wchar_t));
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = (target[0] >= L'0' && target[0] <= L'9') ? (DWORD)wcstoul(target, nullptr, 0) : FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto qsi = (NtQsi)GetProcAddress(nt, "NtQuerySystemInformation");
    auto dup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto qiw = (NtQiw)GetProcAddress(nt, "NtQueryInformationWorkerFactory");

    HANDLE dupProcess = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!dupProcess) { printf("open(dup) failed %lu\n", GetLastError()); return 3; }

    auto snapshot = [&](std::vector<unsigned char>& buffer) -> SysSnap* {
        buffer.assign(1u << 22, 0);
        ULONG needed = 0;
        LONG status = (LONG)0xC0000004;
        for (int i = 0; i < 8 && status == (LONG)0xC0000004; ++i) {
            status = qsi(64, buffer.data(), (ULONG)buffer.size(), &needed);
            if (status == (LONG)0xC0000004) buffer.assign(needed + (1u << 20), 0);
        }
        return status < 0 ? nullptr : (SysSnap*)buffer.data();
    };

    std::vector<unsigned char> handleBuffer;
    SysSnap* snap = snapshot(handleBuffer);
    if (!snap) { printf("handle snapshot failed\n"); return 4; }

    std::vector<uintptr_t> ports;
    struct Factory { HANDLE original; HANDLE local; FactoryInfo info; };
    std::vector<Factory> factories;

    for (ULONG_PTR i = 0; i < snap->Count; ++i) {
        const SysEntry& e = snap->Entries[i];
        if ((DWORD)e.Pid != pid) continue;
        HANDLE local = nullptr;
        if (dup(dupProcess, (HANDLE)e.Handle, GetCurrentProcess(), &local, 0, 0, 2) < 0) continue;
        std::wstring type = ObjectType(local);
        if (type == L"TpWorkerFactory") {
            FactoryInfo info{};
            ULONG returned = 0;
            if (qiw(local, 7, &info, sizeof(info), &returned) >= 0)
                factories.push_back({ (HANDLE)e.Handle, local, info });
            else
                CloseHandle(local);
        } else if (type == L"IoCompletion") {
            ports.push_back(e.Handle);
            CloseHandle(local);
        } else {
            CloseHandle(local);
        }
    }

    printf("pid=%lu factories=%zu ports=%zu\n", (unsigned long)pid, factories.size(), ports.size());
    if (factories.empty() || ports.empty()) return 5;

    HANDLE hp = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, pid);
    if (!hp) { printf("open(vm_read) failed %lu\n", GetLastError()); return 6; }

    auto isPort = [&](uintptr_t value) {
        if (!value) return false;
        for (auto p : ports) if (p == value) return true;
        return false;
    };

    struct Pool { uintptr_t address; HANDLE factoryHandle; uintptr_t portHandle; ULONG workers; ULONG maximum; };
    std::vector<Pool> pools;

    for (const auto& f : factories) {
        uintptr_t pool = (uintptr_t)f.info.StartParameter;
        printf("  factory 0x%llX min=%lu max=%lu total=%lu start=0x%llX pool=0x%llX\n",
               (unsigned long long)(uintptr_t)f.original,
               (unsigned long)f.info.ThreadMinimum, (unsigned long)f.info.ThreadMaximum,
               (unsigned long)f.info.TotalWorkerCount,
               (unsigned long long)(uintptr_t)f.info.StartRoutine,
               (unsigned long long)pool);

        if (pool < 0x10000) { printf("    pool pointer implausible, skipping\n"); continue; }

        uintptr_t block[0x90 / 8]{};   // room for the fields we check
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, (LPCVOID)pool, block, 0x20, &got) || got < 0x10) {
            printf("    pool unreadable (error %lu)\n", GetLastError());
            continue;
        }

        uintptr_t factoryField = 0, portField = 0;
        SIZE_T read = 0;
        ReadProcessMemory(hp, (LPCVOID)(pool + 0x38), &factoryField, 8, &read);
        ReadProcessMemory(hp, (LPCVOID)(pool + 0x40), &portField, 8, &read);
        printf("    pool+0x38=0x%llX pool+0x40=0x%llX\n",
               (unsigned long long)factoryField, (unsigned long long)portField);

        if (factoryField != (uintptr_t)f.original) {
            printf("    factory handle mismatch, not the pool\n");
            continue;
        }
        if (!isPort(portField)) {
            printf("    +0x40 is not a live IoCompletion handle\n");
            continue;
        }
        pools.push_back({ pool, f.original, portField, f.info.TotalWorkerCount, f.info.ThreadMaximum });
        printf("    => POOL confirmed: address=0x%llX factory=0x%llX port=0x%llX\n",
               (unsigned long long)pool, (unsigned long long)(uintptr_t)f.original,
               (unsigned long long)portField);
    }

    printf("confirmed pools=%zu\n", pools.size());
    for (const auto& p : pools)
        printf("POOL address=0x%llX factory=0x%llX port=0x%llX total=%lu max=%lu\n",
               (unsigned long long)p.address, (unsigned long long)(uintptr_t)p.factoryHandle,
               (unsigned long long)p.portHandle, (unsigned long)p.workers, (unsigned long)p.maximum);

    for (auto& f : factories) CloseHandle(f.local);
    CloseHandle(hp);
    CloseHandle(dupProcess);
    return pools.empty() ? 7 : 0;
}
