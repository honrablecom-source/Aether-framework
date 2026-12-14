// Locates the process's TP_POOL by searching committed memory for the worker
// start routine pointer. The pool keeps its own copy of that pointer in heap
// memory, and a heap copy is writable even when the module page it came from is
// immutable. Read-only scan: reports every hit with the region that holds it.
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

static std::vector<uintptr_t> FindStartRoutines(DWORD pid) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto qsi = (NtQsi)GetProcAddress(nt, "NtQuerySystemInformation");
    auto dup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto qo = (NtQo)GetProcAddress(nt, "NtQueryObject");
    auto qiw = (NtQiw)GetProcAddress(nt, "NtQueryInformationWorkerFactory");

    std::vector<uintptr_t> found;
    HANDLE hp = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) return found;

    std::vector<unsigned char> buffer(1u << 22);
    ULONG needed = 0;
    LONG status = (LONG)0xC0000004;
    for (int i = 0; i < 6 && status == (LONG)0xC0000004; ++i) {
        status = qsi(64, buffer.data(), (ULONG)buffer.size(), &needed);
        if (status == (LONG)0xC0000004) buffer.resize(needed + (1u << 20));
    }
    if (status < 0) { CloseHandle(hp); return found; }

    auto* snap = (SysSnap*)buffer.data();
    unsigned char typeBuffer[0x400]{};
    for (ULONG_PTR i = 0; i < snap->Count; ++i) {
        const SysEntry& e = snap->Entries[i];
        if ((DWORD)e.Pid != pid) continue;
        HANDLE local = nullptr;
        if (dup(hp, (HANDLE)e.Handle, GetCurrentProcess(), &local, 0, 0, 2) < 0) continue;
        ULONG returned = 0;
        if (qo(local, 2, typeBuffer, sizeof(typeBuffer), &returned) >= 0) {
            auto* ti = (ObjTypeInfo*)typeBuffer;
            std::wstring name(ti->TypeName.Buffer, ti->TypeName.Length / sizeof(wchar_t));
            if (name == L"TpWorkerFactory") {
                FactoryInfo info{};
                if (qiw(local, 7, &info, sizeof(info), &returned) >= 0 && info.StartRoutine) {
                    uintptr_t value = (uintptr_t)info.StartRoutine;
                    if (std::find(found.begin(), found.end(), value) == found.end()) found.push_back(value);
                }
            }
        }
        CloseHandle(local);
    }
    CloseHandle(hp);
    return found;
}

int wmain(int argc, wchar_t** argv) {
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = (target[0] >= L'0' && target[0] <= L'9') ? (DWORD)wcstoul(target, nullptr, 0) : FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    std::vector<uintptr_t> routines = FindStartRoutines(pid);
    if (routines.empty()) { printf("no worker factory\n"); return 3; }
    printf("pid=%lu start routines:", (unsigned long)pid);
    for (auto r : routines) printf(" 0x%llX", (unsigned long long)r);
    printf("\n");

    HANDLE hp = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) { printf("open failed %lu\n", GetLastError()); return 4; }

    const size_t chunk = 1u << 20;
    std::vector<unsigned char> data(chunk);
    uintptr_t address = 0x10000;
    int hits = 0;
    unsigned long long scanned = 0;

    MEMORY_BASIC_INFORMATION mbi{};
    while (VirtualQueryEx(hp, (LPCVOID)address, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uintptr_t base = (uintptr_t)mbi.BaseAddress;
        uintptr_t end = base + mbi.RegionSize;
        if (end <= address) break;

        bool readable = mbi.State == MEM_COMMIT &&
                        (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                        PAGE_EXECUTE_WRITECOPY)) &&
                        !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
        if (!readable) { address = end; continue; }

        for (uintptr_t offset = 0; offset < mbi.RegionSize; offset += chunk) {
            size_t want = mbi.RegionSize - offset < chunk ? (size_t)(mbi.RegionSize - offset) : chunk;
            SIZE_T got = 0;
            if (!ReadProcessMemory(hp, (LPCVOID)(base + offset), data.data(), want, &got) || got < 8) continue;
            scanned += got;
            for (size_t i = 0; i + 8 <= got; i += 8) {
                uintptr_t value = 0;
                memcpy(&value, data.data() + i, sizeof(value));
                for (auto routine : routines) {
                    if (value != routine) continue;
                    ++hits;
                    uintptr_t hitAddress = base + offset + i;
                    size_t window = 0x60;
                    size_t startWindow = i >= window ? i - window : 0;
                    printf("HIT 0x%llX  region base=0x%llX prot=0x%lX type=0x%lX  routine=0x%llX  near:\n",
                           (unsigned long long)hitAddress, (unsigned long long)base,
                           (unsigned long)mbi.Protect, (unsigned long)mbi.Type,
                           (unsigned long long)routine);
                    printf("   ");
                    for (size_t k = startWindow; k < startWindow + window && k < got; k += 8) {
                        uintptr_t q = 0;
                        memcpy(&q, data.data() + k, sizeof(q));
                        printf(" %llX:%llX", (unsigned long long)(base + offset + k), (unsigned long long)q);
                    }
                    printf("\n");
                }
            }
        }
        address = end;
    }

    printf("scanned=%llu MB hits=%d\n", scanned / (1024 * 1024), hits);
    CloseHandle(hp);
    return 0;
}
