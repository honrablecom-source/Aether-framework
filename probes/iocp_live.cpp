// Executes code in a live process through its own thread pool, without writing
// to any loaded image and without creating a thread.
//
//  1. Enumerate the target's TpWorkerFactory handles, ask each for its pool
//     pointer (NtQueryInformationWorkerFactory class 7 -> StartParameter).
//  2. Confirm the pool by checking that pool+0x38 holds that factory handle and
//     pool+0x40 holds a live IoCompletion handle.
//  3. Allocate one page in the target holding a fabricated TP_DIRECT:
//        +0x00 TP_TASK.Callbacks
//        +0x10 TP_TASK.ListEntry            (self-referential)
//        +0x28 TP_DIRECT.IoCompletionList   (self-referential)
//        +0x38 TP_DIRECT.Callback           <- ntdll calls this
//        +0x60 callback table
//        +0x80 stub: flag byte := 1; ret
//  4. Post that page as a completion packet. A pool worker dequeues it, calls
//     the callback, and unlinks the lists.
//
// Run against a disposable host first; the same code is what the injector uses.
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
using NtSiw = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG);
using NtSetIo = LONG(NTAPI*)(HANDLE, PVOID, PVOID, LONG, ULONG_PTR);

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

struct Pool { HANDLE factory; HANDLE factoryLocal; HANDLE port; HANDLE portLocal; uintptr_t address; ULONG workers; ULONG maximum; };

struct Factory { HANDLE original; HANDLE local; FactoryInfo info; };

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
    const bool spawnWorker = true;

    DWORD pid = (target[0] >= L'0' && target[0] <= L'9') ? (DWORD)wcstoul(target, nullptr, 0) : FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto qsi = (NtQsi)GetProcAddress(nt, "NtQuerySystemInformation");
    auto dup = (NtDup)GetProcAddress(nt, "NtDuplicateObject");
    auto qiw = (NtQiw)GetProcAddress(nt, "NtQueryInformationWorkerFactory");
    auto siw = (NtSiw)GetProcAddress(nt, "NtSetInformationWorkerFactory");
    auto setIo = (NtSetIo)GetProcAddress(nt, "NtSetIoCompletion");

    HANDLE dupProcess = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!dupProcess) { printf("open(dup) failed %lu\n", GetLastError()); return 3; }

    std::vector<unsigned char> handleBuffer(1u << 22);
    ULONG needed = 0;
    LONG status = (LONG)0xC0000004;
    for (int i = 0; i < 8 && status == (LONG)0xC0000004; ++i) {
        status = qsi(64, handleBuffer.data(), (ULONG)handleBuffer.size(), &needed);
        if (status == (LONG)0xC0000004) handleBuffer.assign(needed + (1u << 20), 0);
    }
    if (status < 0) { printf("handle snapshot failed\n"); return 4; }

    auto* snap = (SysSnap*)handleBuffer.data();
    std::vector<Factory> factories;
    std::vector<HANDLE> portHandles;
    std::vector<HANDLE> portLocals;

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
        } else if (type == L"IoCompletion") {
            portHandles.push_back((HANDLE)e.Handle);
            portLocals.push_back(local);
            continue;
        }
        CloseHandle(local);
    }

    printf("pid=%lu factories=%zu ports=%zu\n", (unsigned long)pid, factories.size(), portHandles.size());

    HANDLE hp = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                            PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, pid);
    if (!hp) { printf("open(vm) failed %lu\n", GetLastError()); return 5; }

    auto portOf = [&](uintptr_t value) -> int {
        for (size_t i = 0; i < portHandles.size(); ++i)
            if ((uintptr_t)portHandles[i] == value) return (int)i;
        return -1;
    };

    std::vector<Pool> pools;
    for (auto& f : factories) {
        uintptr_t pool = (uintptr_t)f.info.StartParameter;
        if (pool < 0x10000) continue;
        uintptr_t factoryField = 0, portField = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, (LPCVOID)(pool + 0x38), &factoryField, 8, &got) || got != 8) continue;
        if (!ReadProcessMemory(hp, (LPCVOID)(pool + 0x40), &portField, 8, &got) || got != 8) continue;
        if (factoryField != (uintptr_t)f.original) continue;
        int index = portOf(portField);
        if (index < 0) continue;
        pools.push_back({ f.original, f.local, portHandles[index], portLocals[index], pool,
                          f.info.TotalWorkerCount, f.info.ThreadMaximum });
    }
    printf("confirmed pools=%zu\n", pools.size());
    if (pools.empty()) return 6;

    // Ample stack: the worker runs the callback on its own thread.
    const SIZE_T pageSize = 0x1000;
    std::vector<unsigned char> page(pageSize, 0);

    void* remote = VirtualAllocEx(hp, nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!remote) { printf("alloc failed %lu\n", GetLastError()); return 7; }
    const uintptr_t base = (uintptr_t)remote;
    const uintptr_t stub = base + 0x80;
    const uintptr_t table = base + 0x60;
    const uintptr_t flag = base + 0xC0;

    // mov rax, flag ; mov byte [rax], 1 ; ret
    size_t n = 0;
    unsigned char* code = page.data() + 0x80;
    code[n++] = 0x48; code[n++] = 0xB8;
    for (int b = 0; b < 8; ++b) code[n++] = (unsigned char)((flag >> (8 * b)) & 0xFF);
    code[n++] = 0xC6; code[n++] = 0x00; code[n++] = 0x01;
    code[n++] = 0xC3;

    auto put = [&](uintptr_t offset, uintptr_t value) { memcpy(page.data() + offset, &value, 8); };
    put(0x00, table);            // TP_TASK.Callbacks
    put(0x38, stub);             // TP_DIRECT.Callback  <- dispatched
    put(0x60, stub);             // callbacks table Execute
    put(0x68, stub);             // callbacks table Unposted
    put(0x10, base + 0x10);      // TP_TASK.ListEntry.Flink
    put(0x18, base + 0x10);      // TP_TASK.ListEntry.Blink
    put(0x28, base + 0x28);      // IoCompletionInformationList.Flink
    put(0x30, base + 0x28);      // IoCompletionInformationList.Blink

    if (!WriteProcessMemory(hp, remote, page.data(), pageSize, nullptr)) {
        printf("page write failed %lu\n", GetLastError());
        VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
        return 8;
    }

    for (auto& p : pools) {
        printf("pool 0x%llX factory=0x%llX port=0x%llX total=%lu max=%lu\n",
               (unsigned long long)p.address, (unsigned long long)(uintptr_t)p.factory,
               (unsigned long long)(uintptr_t)p.port, (unsigned long)p.workers, (unsigned long)p.maximum);

        if (spawnWorker && p.workers == 0 && p.maximum != 0) {
            ULONG minimum = 1;
            LONG set = siw(p.factoryLocal, 4, &minimum, sizeof(minimum));
            printf("  nudged worker: 0x%08lX\n", (unsigned long)set);
            Sleep(200);
        }

        unsigned char zero = 0;
        WriteProcessMemory(hp, (LPVOID)flag, &zero, 1, nullptr);

        LONG post = setIo(p.portLocal, (PVOID)base, nullptr, 0, 0);
        Sleep(400);

        unsigned char result = 0;
        SIZE_T got = 0;
        ReadProcessMemory(hp, (LPCVOID)flag, &result, 1, &got);
        printf("  post=0x%08lX executed=%s\n", (unsigned long)post, result ? "YES" : "no");
        if (result) {
            printf("RESULT port=0x%llX pool=0x%llX\n",
                   (unsigned long long)(uintptr_t)p.port, (unsigned long long)p.address);
            Sleep(300);   // let the worker finish cleanup before we free the page
            VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
            for (auto& f : factories) CloseHandle(f.local);
            for (auto h : portLocals) CloseHandle(h);
            CloseHandle(hp);
            CloseHandle(dupProcess);
            return 0;
        }
    }

    printf("RESULT none executed\n");
    VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
    for (auto& f : factories) CloseHandle(f.local);
    for (auto h : portLocals) CloseHandle(h);
    CloseHandle(hp);
    CloseHandle(dupProcess);
    return 9;
}
