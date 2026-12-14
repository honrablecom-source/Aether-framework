// Measures exactly which memory operations a live target permits: page
// protection change on ntdll, direct writes, and fresh allocation. Each step
// reports the raw NTSTATUS or Win32 error so the failure is unambiguous.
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
using NtProt = LONG(NTAPI*)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);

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

static uintptr_t FindStartRoutine(DWORD pid) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto qsi = (NtQsi)GetProcAddress(nt, "NtQuerySystemInformation");
    auto dup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto qo = (NtQo)GetProcAddress(nt, "NtQueryObject");
    auto qiw = (NtQiw)GetProcAddress(nt, "NtQueryInformationWorkerFactory");

    HANDLE hp = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) return 0;

    std::vector<unsigned char> buffer(1u << 22);
    ULONG needed = 0;
    LONG status = (LONG)0xC0000004;
    for (int i = 0; i < 6 && status == (LONG)0xC0000004; ++i) {
        status = qsi(64, buffer.data(), (ULONG)buffer.size(), &needed);
        if (status == (LONG)0xC0000004) buffer.resize(needed + (1u << 20));
    }
    if (status < 0) { CloseHandle(hp); return 0; }

    auto* snap = (SysSnap*)buffer.data();
    unsigned char typeBuffer[0x400]{};
    uintptr_t best = 0;
    ULONG bestMax = 0;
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
                    if (info.ThreadMaximum >= bestMax) { bestMax = info.ThreadMaximum; best = (uintptr_t)info.StartRoutine; }
                }
            }
        }
        CloseHandle(local);
    }
    CloseHandle(hp);
    return best;
}

int wmain(int argc, wchar_t** argv) {
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = (target[0] >= L'0' && target[0] <= L'9') ? (DWORD)wcstoul(target, nullptr, 0) : FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }
    printf("pid=%lu\n", (unsigned long)pid);

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("OpenProcess(ALL_ACCESS) -> %p err=%lu\n", (void*)hp, hp ? 0ul : GetLastError());
    if (!hp) {
        hp = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                         PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE,
                         FALSE, pid);
        printf("OpenProcess(fallback) -> %p err=%lu\n", (void*)hp, hp ? 0ul : GetLastError());
    }
    if (!hp) return 3;

    const uintptr_t startRoutine = FindStartRoutine(pid);
    printf("worker start routine = 0x%llX\n", (unsigned long long)startRoutine);
    if (!startRoutine) { CloseHandle(hp); return 4; }

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQueryEx(hp, (LPCVOID)startRoutine, &mbi, sizeof(mbi))) {
        printf("page: base=0x%llX size=0x%llX state=0x%lX protect=0x%lX type=0x%lX\n",
               (unsigned long long)mbi.BaseAddress, (unsigned long long)mbi.RegionSize,
               (unsigned long)mbi.State, (unsigned long)mbi.Protect, (unsigned long)mbi.Type);
    }

    unsigned char saved[16]{};
    SIZE_T read = 0;
    if (ReadProcessMemory(hp, (LPCVOID)startRoutine, saved, sizeof(saved), &read)) {
        printf("ReadProcessMemory ok (%llu bytes):", (unsigned long long)read);
        for (int i = 0; i < 12; ++i) printf(" %02X", saved[i]);
        printf("\n");
    } else {
        printf("ReadProcessMemory failed err=%lu\n", GetLastError());
    }

    auto ntProt = (NtProt)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtProtectVirtualMemory");
    struct Attempt { ULONG protect; const char* name; };
    const Attempt attempts[] = {
        { PAGE_READWRITE,             "PAGE_READWRITE" },
        { PAGE_EXECUTE_WRITECOPY,     "PAGE_EXECUTE_WRITECOPY" },
        { PAGE_WRITECOPY,             "PAGE_WRITECOPY" },
        { PAGE_READONLY,              "PAGE_READONLY" },
        { PAGE_EXECUTE_READWRITE,     "PAGE_EXECUTE_READWRITE" },
        { PAGE_NOACCESS,              "PAGE_NOACCESS" },
    };

    printf("--- protection changes on the ntdll worker start routine ---\n");
    for (const auto& attempt : attempts) {
        void* base = (void*)startRoutine;
        SIZE_T size = 16;
        ULONG previous = 0;
        LONG status = ntProt(hp, &base, &size, attempt.protect, &previous);
        printf("  %-24s status=0x%08lX old=0x%lX\n", attempt.name,
               (unsigned long)status, (unsigned long)previous);
        if (status >= 0) {
            void* restoreBase = (void*)startRoutine;
            SIZE_T restoreSize = 16;
            ULONG ignored = 0;
            ntProt(hp, &restoreBase, &restoreSize, previous, &ignored);
        }
    }

    printf("--- same matrix on a private allocation (baseline) ---\n");
    void* fresh = VirtualAllocEx(hp, nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    printf("  alloc -> %p err=%lu\n", fresh, fresh ? 0ul : GetLastError());
    if (fresh) {
        for (const auto& attempt : attempts) {
            void* base = fresh;
            SIZE_T size = 0x1000;
            ULONG previous = 0;
            LONG status = ntProt(hp, &base, &size, attempt.protect, &previous);
            printf("  %-24s status=0x%08lX\n", attempt.name, (unsigned long)status);
        }
        VirtualFreeEx(hp, fresh, 0, MEM_RELEASE);
    }

    printf("--- write into ntdll after a read-write protect ---\n");
    {
        void* base = (void*)startRoutine;
        SIZE_T size = 16;
        ULONG previous = 0;
        LONG status = ntProt(hp, &base, &size, PAGE_READWRITE, &previous);
        printf("  protect RW status=0x%08lX\n", (unsigned long)status);
        if (status >= 0) {
            unsigned char probeByte = saved[0];
            SIZE_T written = 0;
            printf("  write -> %s err=%lu\n",
                   WriteProcessMemory(hp, (LPVOID)startRoutine, &probeByte, 1, &written) ? "ok" : "failed",
                   GetLastError());
            void* restoreBase = (void*)startRoutine;
            SIZE_T restoreSize = 16;
            ULONG ignored = 0;
            LONG back = ntProt(hp, &restoreBase, &restoreSize, previous, &ignored);
            printf("  restore status=0x%08lX (previous=0x%lX)\n", (unsigned long)back, (unsigned long)previous);
        }
    }

    CloseHandle(hp);
    return 0;
}
