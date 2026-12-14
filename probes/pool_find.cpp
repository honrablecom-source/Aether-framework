// Identifies the process's thread-pool completion port by structure, not by
// trying handles: the pool object holds both its worker-factory handle and its
// completion-port handle in adjacent fields, so a heap block that contains the
// known factory handle next to a live IoCompletion handle is the pool.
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
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = (target[0] >= L'0' && target[0] <= L'9') ? (DWORD)wcstoul(target, nullptr, 0) : FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto qsi = (NtQsi)GetProcAddress(nt, "NtQuerySystemInformation");
    auto dup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto qiw = (NtQiw)GetProcAddress(nt, "NtQueryInformationWorkerFactory");

    HANDLE dupProcess = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!dupProcess) { printf("open(dup) failed %lu\n", GetLastError()); return 3; }

    std::vector<unsigned char> handleBuffer(1u << 22);
    ULONG needed = 0;
    LONG status = (LONG)0xC0000004;
    for (int i = 0; i < 6 && status == (LONG)0xC0000004; ++i) {
        status = qsi(64, handleBuffer.data(), (ULONG)handleBuffer.size(), &needed);
        if (status == (LONG)0xC0000004) handleBuffer.resize(needed + (1u << 20));
    }
    if (status < 0) { printf("handle snapshot failed 0x%08lX\n", (unsigned long)status); return 4; }

    std::vector<uintptr_t> factories;
    std::vector<uintptr_t> ports;
    auto* snap = (SysSnap*)handleBuffer.data();
    for (ULONG_PTR i = 0; i < snap->Count; ++i) {
        const SysEntry& e = snap->Entries[i];
        if ((DWORD)e.Pid != pid) continue;
        HANDLE local = nullptr;
        if (dup(dupProcess, (HANDLE)e.Handle, GetCurrentProcess(), &local, 0, 0, 2) < 0) continue;
        std::wstring type = ObjectType(local);
        if (type == L"TpWorkerFactory") {
            FactoryInfo info{};
            ULONG returned = 0;
            if (qiw(local, 7, &info, sizeof(info), &returned) >= 0 && info.StartRoutine)
                factories.push_back(e.Handle);
        } else if (type == L"IoCompletion") {
            ports.push_back(e.Handle);
        }
        CloseHandle(local);
    }

    printf("pid=%lu factories=%zu ports=%zu\n", (unsigned long)pid, factories.size(), ports.size());
    for (auto f : factories) printf("  factory handle 0x%llX\n", (unsigned long long)f);
    for (auto p : ports) printf("  port handle 0x%llX\n", (unsigned long long)p);
    if (factories.empty() || ports.empty()) return 5;

    HANDLE hp = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, pid);
    if (!hp) { printf("open(read) failed %lu\n", GetLastError()); return 6; }

    auto isPort = [&](uintptr_t value) {
        if (value == 0) return false;
        for (auto p : ports) if (p == value) return true;
        return false;
    };

    const size_t chunk = 4u << 20;
    std::vector<unsigned char> data(chunk);
    uintptr_t address = 0x10000;
    int candidates = 0;
    unsigned long long scanned = 0;

    MEMORY_BASIC_INFORMATION mbi{};
    while (VirtualQueryEx(hp, (LPCVOID)address, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uintptr_t base = (uintptr_t)mbi.BaseAddress;
        uintptr_t end = base + mbi.RegionSize;
        if (end <= address) break;

        bool heapLike = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                        (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_EXECUTE_READWRITE);
        if (!heapLike) { address = end; continue; }

        for (uintptr_t offset = 0; offset < mbi.RegionSize; offset += chunk) {
            size_t want = mbi.RegionSize - offset < chunk ? (size_t)(mbi.RegionSize - offset) : chunk;
            SIZE_T got = 0;
            if (!ReadProcessMemory(hp, (LPCVOID)(base + offset), data.data(), want, &got) || got < 16) continue;
            scanned += got;

            for (size_t i = 0; i + 8 <= got; i += 8) {
                uintptr_t value = 0;
                memcpy(&value, data.data() + i, sizeof(value));
                if (value == 0) continue;

                bool isFactory = false;
                for (auto f : factories) if (f == value) { isFactory = true; break; }
                if (!isFactory) continue;

                uintptr_t blockAddress = base + offset + i;
                // The pool keeps the factory handle and the port handle in
                // adjacent fields, so only neighbouring slots count.
                for (int delta = -0x10; delta <= 0x10; delta += 8) {
                    if (delta == 0) continue;
                    long long at = (long long)i + delta;
                    if (at < 0 || (size_t)at + 8 > got) continue;
                    uintptr_t other = 0;
                    memcpy(&other, data.data() + at, sizeof(other));
                    if (!isPort(other)) continue;
                    ++candidates;
                    printf("CANDIDATE factoryField=0x%llX factory=0x%llX port=0x%llX (delta %+d)\n",
                           (unsigned long long)blockAddress, (unsigned long long)value,
                           (unsigned long long)other, delta);
                    // Print the block around the pair so the layout is visible.
                    size_t windowStart = (i > 0x40) ? i - 0x40 : 0;
                    printf("   ");
                    for (size_t k = windowStart; k < windowStart + 0x80 && k + 8 <= got; k += 8) {
                        uintptr_t q = 0;
                        memcpy(&q, data.data() + k, sizeof(q));
                        printf("%c%llX=%llX", (k == i ? '*' : ' '),
                               (unsigned long long)(base + offset + k), (unsigned long long)q);
                    }
                    printf("\n");
                }
            }
        }
        address = end;
    }

    printf("scanned=%llu MB candidates=%d\n", scanned / (1024 * 1024), candidates);
    CloseHandle(hp);
    CloseHandle(dupProcess);
    return candidates ? 0 : 7;
}
