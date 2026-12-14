// Probe: can a foreign process still reach the target's thread-pool worker
// factory? Enumerates the target's handles, identifies object types, and for a
// TpWorkerFactory reads its basic information. Read-only: it never sets anything.
#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>

using NtQIP = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtDup = LONG(NTAPI*)(HANDLE, HANDLE, HANDLE, PHANDLE, ULONG, ULONG, ULONG);
using NtQIW = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtQO = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

struct UniStr { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };

struct ObjTypeInfo {
    UniStr TypeName;
    ULONG TotalNumberOfObjects;
    ULONG TotalNumberOfHandles;
    ULONG TotalPagedPoolUsage;
    ULONG TotalNonPagedPoolUsage;
    ULONG TotalNamePoolUsage;
    ULONG TotalHandleTableUsage;
    ULONG HighWaterNumberOfObjects;
    ULONG HighWaterNumberOfHandles;
    ULONG HighWaterPagedPoolUsage;
    ULONG HighWaterNonPagedPoolUsage;
    ULONG HighWaterNamePoolUsage;
    ULONG HighWaterHandleTableUsage;
    ULONG InvalidAttributes;
    GENERIC_MAPPING GenericMapping;
    ULONG ValidAccessMask;
    BOOLEAN SecurityRequired;
    BOOLEAN MaintainHandleCount;
    UCHAR TypeIndex;
    CHAR ReservedByte;
    ULONG PoolType;
    ULONG DefaultPagedPoolCharge;
    ULONG DefaultNonPagedPoolCharge;
};

struct HandleEntry {
    HANDLE HandleValue;
    ULONG_PTR HandleCount;
    ULONG_PTR PointerCount;
    ULONG GrantedAccess;
    USHORT ObjectTypeIndex;
    USHORT HandleAttributes;
    ULONG Reserved;
};

struct SystemHandleEntry {
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};

struct SystemHandleSnapshot {
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    SystemHandleEntry Handles[1];
};

struct WorkerFactoryBasicInfo {
    LARGE_INTEGER Timeout;
    LARGE_INTEGER RetryTimeout;
    LARGE_INTEGER IdleTimeout;
    BOOLEAN Paused;
    BOOLEAN TimerSet;
    BOOLEAN QueuedToExWorker;
    BOOLEAN MayCreate;
    BOOLEAN CreateInProgress;
    BOOLEAN InsertedIntoQueue;
    BOOLEAN Shutdown;
    ULONG BindingCount;
    ULONG ThreadMinimum;
    ULONG ThreadMaximum;
    ULONG PendingWorkerCount;
    ULONG WaitingWorkerCount;
    ULONG TotalWorkerCount;
    ULONG ReleaseCount;
    LONGLONG InfiniteWaitGoal;
    PVOID StartRoutine;
    PVOID StartParameter;
    HANDLE ProcessId;
    SIZE_T StackReserve;
    SIZE_T StackCommit;
    LONG LastThreadCreationStatus;
};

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


static void PrintModuleBase(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, L"ntdll.dll") == 0) {
                printf("ntdll base=0x%llX size=0x%llX\n",
                       (unsigned long long)(uintptr_t)me.modBaseAddr,
                       (unsigned long long)me.modBaseSize);
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
}
int wmain(int argc, wchar_t** argv) {
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    const DWORD pid = FindPid(target);
    if (!pid) { printf("process not running: %ls\n", target); return 2; }
    printf("pid=%lu\n", pid);

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto NtOpenProcess = (LONG(NTAPI*)(PHANDLE, ULONG, PVOID, void*))GetProcAddress(nt, "NtOpenProcess");
    auto ntQip = (NtQIP)GetProcAddress(nt, "NtQueryInformationProcess");
    auto ntDup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto ntQo = (NtQO)GetProcAddress(nt, "NtQueryObject");
    auto ntQiw = (NtQIW)GetProcAddress(nt, "NtQueryInformationWorkerFactory");

    // The exact rights a worker-factory hijack needs.
    const ULONG access = 0x0008 /*VM_OPERATION*/ | 0x0010 /*VM_READ*/ | 0x0020 /*VM_WRITE*/
                       | 0x0400 /*QUERY_INFORMATION*/ | 0x0040 /*DUP_HANDLE*/ | 0x0800 /*SET_INFORMATION*/;

    struct ObjAttrs { ULONG Length; HANDLE Root; PVOID Name; ULONG Attributes; };
    struct ClientId { HANDLE Process; HANDLE Thread; };
    ObjAttrs oa{ sizeof(ObjAttrs), nullptr, nullptr, 0 };
    ClientId cid{ (HANDLE)(ULONG_PTR)pid, nullptr };

    HANDLE hp = nullptr;
    LONG st = NtOpenProcess(&hp, access, &oa, &cid);
    printf("NtOpenProcess status=0x%08lX handle=%p\n", (unsigned long)st, (void*)hp);
    if (st < 0) return 3;

    auto ntQsi = (LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG))GetProcAddress(nt, "NtQuerySystemInformation");

    std::vector<unsigned char> buf(1 << 22);
    ULONG needed = 0;
    for (int attempt = 0; attempt < 4; ++attempt) {
        st = ntQsi(64 /*SystemExtendedHandleInformation*/, buf.data(), (ULONG)buf.size(), &needed);
        if (st != (LONG)0xC0000004) break;
        buf.resize(needed + (1 << 20));
    }
    if (st < 0) { printf("NtQuerySystemInformation failed 0x%08lX\n", (unsigned long)st); return 4; }

    auto* snap = reinterpret_cast<SystemHandleSnapshot*>(buf.data());
    printf("system handles=%llu\n", (unsigned long long)snap->NumberOfHandles);

    int factories = 0, iocps = 0, mine = 0;
    for (ULONG_PTR i = 0; i < snap->NumberOfHandles; ++i) {
        const auto& e = snap->Handles[i];
        if ((DWORD)e.UniqueProcessId != pid) continue;
        ++mine;

        HANDLE local = nullptr;
        if (ntDup(hp, (HANDLE)e.HandleValue, GetCurrentProcess(), &local, 0, 0, 0x00000002 /*SAME_ACCESS*/) < 0)
            continue;

        unsigned char typeBuf[0x1000]{};
        ULONG returned = 0;
        if (ntQo(local, 2 /*ObjectTypeInformation*/, typeBuf, sizeof(typeBuf), &returned) >= 0) {
            auto* ti = reinterpret_cast<ObjTypeInfo*>(typeBuf);
            std::wstring name(ti->TypeName.Buffer, ti->TypeName.Length / sizeof(wchar_t));
            if (name == L"TpWorkerFactory") {
                ++factories;
                WorkerFactoryBasicInfo info{};
                ULONG out = 0;
                LONG q = ntQiw(local, 7 /*WorkerFactoryBasicInformation*/, &info, sizeof(info), &out);
                printf("  worker factory handle=0x%llX query=0x%08lX startRoutine=%p startParam=%p min=%lu max=%lu total=%lu reserve=0x%llX\n",
                       (unsigned long long)e.HandleValue, (unsigned long)q,
                       info.StartRoutine, info.StartParameter, info.ThreadMinimum, info.ThreadMaximum,
                       info.TotalWorkerCount, (unsigned long long)info.StackReserve);
            }
            else if (name == L"IoCompletion") {
                ++iocps;
            }
        }
        CloseHandle(local);
    }

    printf("target_handles=%d worker_factories=%d io_completions=%d", mine, factories, iocps);
    PrintModuleBase(pid);
    CloseHandle(hp);
    return factories ? 0 : 1;
}

