#include "inject.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <vector>
#include <cstring>

namespace {

struct DelayDescriptor {
    DWORD attributes;
    DWORD dllNameRva;
    DWORD moduleHandleRva;
    DWORD iatRva;
    DWORD intRva;
    DWORD boundIatRva;
    DWORD unloadIatRva;
    DWORD timestamp;
};

bool ReadWholeFile(const std::wstring& path, std::vector<unsigned char>& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0) { CloseHandle(f); return false; }
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    bool ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) && read == out.size();
    CloseHandle(f);
    return ok;
}

std::wstring BaseName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

uintptr_t RemoteModuleBase(DWORD pid, const std::wstring& name, DWORD* sizeOut) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    uintptr_t base = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, name.c_str()) == 0) {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                if (sizeOut) *sizeOut = me.modBaseSize;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return base;
}

bool WriteRemote(HANDLE hp, uintptr_t addr, const void* data, size_t n) {
    DWORD old = 0;
    VirtualProtectEx(hp, reinterpret_cast<LPVOID>(addr), n, PAGE_EXECUTE_READWRITE, &old);
    SIZE_T wrote = 0;
    bool ok = WriteProcessMemory(hp, reinterpret_cast<LPVOID>(addr), data, n, &wrote) && wrote == n;
    DWORD tmp = 0;
    VirtualProtectEx(hp, reinterpret_cast<LPVOID>(addr), n, old, &tmp);
    return ok;
}

uintptr_t LoadLibraryRemote(HANDLE hp, const std::wstring& path) {
    SIZE_T bytes = (path.size() + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(hp, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return 0;
    WriteProcessMemory(hp, mem, path.c_str(), bytes, nullptr);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto fn = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(hp, nullptr, 0, fn, mem, 0, nullptr);
    uintptr_t base = 0;
    if (th) {
        WaitForSingleObject(th, 8000);
        DWORD code = 0;
        if (GetExitCodeThread(th, &code)) base = code;
        CloseHandle(th);
    }
    VirtualFreeEx(hp, mem, 0, MEM_RELEASE);
    return base;
}

uintptr_t MapLocalToRemote(HANDLE hp, DWORD pid, uintptr_t localAddr) {
    if (!localAddr) return 0;
    HMODULE owner = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(localAddr), &owner) || !owner)
        return 0;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(owner, path, MAX_PATH);
    std::wstring mod = BaseName(path);
    DWORD size = 0;
    uintptr_t remoteBase = RemoteModuleBase(pid, mod, &size);
    if (!remoteBase) remoteBase = LoadLibraryRemote(hp, path);
    if (!remoteBase) return 0;
    return remoteBase + (localAddr - reinterpret_cast<uintptr_t>(owner));
}

size_t RvaToOffset(const IMAGE_NT_HEADERS64* nt, DWORD rva) {
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        DWORD vsize = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + vsize)
            return static_cast<size_t>(rva - sec->VirtualAddress + sec->PointerToRawData);
    }
    return rva;
}

FARPROC ResolveByThunk(const unsigned char* file, const IMAGE_NT_HEADERS64* nt,
                       const IMAGE_THUNK_DATA64& thunk, HMODULE local) {
    if (IMAGE_SNAP_BY_ORDINAL64(thunk.u1.Ordinal)) {
        WORD ordinal = static_cast<WORD>(IMAGE_ORDINAL64(thunk.u1.Ordinal));
        return GetProcAddress(local, reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(ordinal)));
    }
    auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(file + RvaToOffset(nt, thunk.u1.AddressOfData));
    return GetProcAddress(local, reinterpret_cast<LPCSTR>(ibn->Name));
}

bool ResolveImports(HANDLE hp, DWORD pid, uintptr_t base, const std::vector<unsigned char>& file,
                    const IMAGE_NT_HEADERS64* nt, const LogFn& log) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.Size == 0) return true;
    auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(file.data() + RvaToOffset(nt, dir.VirtualAddress));
    for (; desc->Name != 0; ++desc) {
        const char* dll = reinterpret_cast<const char*>(file.data() + RvaToOffset(nt, desc->Name));
        HMODULE local = LoadLibraryA(dll);
        if (!local) { log(std::string("import: failed to load ") + dll); return false; }
        DWORD intRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(file.data() + RvaToOffset(nt, intRva));
        for (size_t i = 0; names[i].u1.AddressOfData != 0; ++i) {
            FARPROC proc = ResolveByThunk(file.data(), nt, names[i], local);
            if (!proc) { log(std::string("import: unresolved symbol in ") + dll); return false; }
            uintptr_t remote = MapLocalToRemote(hp, pid, reinterpret_cast<uintptr_t>(proc));
            if (!remote) { log(std::string("import: cannot map ") + dll); return false; }
            uintptr_t slot = base + desc->FirstThunk + i * sizeof(uint64_t);
            if (!WriteRemote(hp, slot, &remote, sizeof(remote))) return false;
        }
    }
    return true;
}

void ResolveDelayImports(HANDLE hp, DWORD pid, uintptr_t base, const std::vector<unsigned char>& file,
                         const IMAGE_NT_HEADERS64* nt) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dir.Size == 0) return;
    auto* d = reinterpret_cast<const DelayDescriptor*>(file.data() + RvaToOffset(nt, dir.VirtualAddress));
    for (; d->dllNameRva != 0; ++d) {
        auto toRva = [&](DWORD v) -> DWORD {
            if (d->attributes & 1) return v;
            return static_cast<DWORD>(v - static_cast<DWORD>(nt->OptionalHeader.ImageBase));
        };
        const char* dll = reinterpret_cast<const char*>(file.data() + RvaToOffset(nt, toRva(d->dllNameRva)));
        HMODULE local = LoadLibraryA(dll);
        if (!local) continue;
        DWORD intRva = toRva(d->intRva);
        DWORD iatRva = toRva(d->iatRva);
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(file.data() + RvaToOffset(nt, intRva));
        for (size_t i = 0; names[i].u1.AddressOfData != 0; ++i) {
            FARPROC proc = ResolveByThunk(file.data(), nt, names[i], local);
            if (!proc) continue;
            uintptr_t remote = MapLocalToRemote(hp, pid, reinterpret_cast<uintptr_t>(proc));
            if (!remote) continue;
            WriteRemote(hp, base + iatRva + i * sizeof(uint64_t), &remote, sizeof(remote));
        }
    }
}

std::vector<unsigned char> BuildPathStub(uintptr_t path, uintptr_t copyFn, uintptr_t lenFn) {
    std::vector<unsigned char> c;
    auto emit = [&](std::initializer_list<unsigned char> v) { c.insert(c.end(), v); };
    auto imm64 = [&](unsigned char op, uintptr_t v) {
        c.push_back(0x48); c.push_back(op);
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((v >> (8 * i)) & 0xFF));
    };
    emit({0x48, 0x83, 0xEC, 0x48});             // sub rsp, 0x48
    emit({0x48, 0x89, 0x54, 0x24, 0x20});       // mov [rsp+0x20], rdx
    emit({0x4C, 0x89, 0x44, 0x24, 0x28});       // mov [rsp+0x28], r8
    emit({0x48, 0x89, 0xD1});                   // mov rcx, rdx
    imm64(0xBA, path);                          // mov rdx, path
    emit({0x4C, 0x8B, 0x44, 0x24, 0x28});       // mov r8, [rsp+0x28]
    imm64(0xB8, copyFn);                        // mov rax, copyFn
    emit({0xFF, 0xD0});                         // call rax
    emit({0x48, 0x8B, 0x4C, 0x24, 0x20});       // mov rcx, [rsp+0x20]
    imm64(0xB8, lenFn);                         // mov rax, lenFn
    emit({0xFF, 0xD0});                         // call rax
    emit({0x48, 0x83, 0xC4, 0x48});             // add rsp, 0x48
    c.push_back(0xC3);                          // ret
    return c;
}

void HookModuleFileName(HANDLE hp, DWORD pid, uintptr_t base, const std::vector<unsigned char>& file,
                        const IMAGE_NT_HEADERS64* nt, const std::wstring& modulePath, const LogFn& log) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.Size == 0) return;
    uintptr_t slotA = 0;
    uintptr_t slotW = 0;
    auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(file.data() + RvaToOffset(nt, dir.VirtualAddress));
    for (; desc->Name != 0; ++desc) {
        DWORD intRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(file.data() + RvaToOffset(nt, intRva));
        for (size_t i = 0; names[i].u1.AddressOfData != 0; ++i) {
            if (IMAGE_SNAP_BY_ORDINAL64(names[i].u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(file.data() + RvaToOffset(nt, names[i].u1.AddressOfData));
            const char* name = reinterpret_cast<const char*>(ibn->Name);
            if (strcmp(name, "GetModuleFileNameA") == 0) slotA = base + desc->FirstThunk + i * sizeof(uint64_t);
            else if (strcmp(name, "GetModuleFileNameW") == 0) slotW = base + desc->FirstThunk + i * sizeof(uint64_t);
        }
    }
    if (!slotA && !slotW) return;

    std::string pathA;
    int ansiLen = WideCharToMultiByte(CP_ACP, 0, modulePath.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (ansiLen > 0) {
        pathA.resize(ansiLen);
        WideCharToMultiByte(CP_ACP, 0, modulePath.c_str(), -1, pathA.data(), ansiLen, nullptr, nullptr);
    }
    size_t bytesA = pathA.size() + 1;
    size_t bytesW = (modulePath.size() + 1) * sizeof(wchar_t);
    void* remoteA = VirtualAllocEx(hp, nullptr, bytesA, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void* remoteW = VirtualAllocEx(hp, nullptr, bytesW, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteA || !remoteW) { log("module-path hook: allocation failed"); return; }
    WriteProcessMemory(hp, remoteA, pathA.c_str(), bytesA, nullptr);
    WriteProcessMemory(hp, remoteW, modulePath.c_str(), bytesW, nullptr);

    HMODULE k32 = LoadLibraryA("kernel32.dll");
    auto mapFn = [&](const char* name) -> uintptr_t {
        FARPROC p = GetProcAddress(k32, name);
        return p ? MapLocalToRemote(hp, pid, reinterpret_cast<uintptr_t>(p)) : 0;
    };
    uintptr_t copyA = mapFn("lstrcpynA");
    uintptr_t lenA = mapFn("lstrlenA");
    uintptr_t copyW = mapFn("lstrcpynW");
    uintptr_t lenW = mapFn("lstrlenW");

    auto install = [&](uintptr_t slot, std::vector<unsigned char> stub) {
        void* mem = VirtualAllocEx(hp, nullptr, stub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!mem) return false;
        if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(mem), stub.data(), stub.size())) return false;
        uintptr_t address = reinterpret_cast<uintptr_t>(mem);
        return WriteRemote(hp, slot, &address, sizeof(address));
    };

    if (slotA && copyA && lenA) install(slotA, BuildPathStub(reinterpret_cast<uintptr_t>(remoteA), copyA, lenA));
    if (slotW && copyW && lenW) install(slotW, BuildPathStub(reinterpret_cast<uintptr_t>(remoteW), copyW, lenW));
    log("module path reported as " + pathA);
}

std::vector<unsigned char> BuildTlsStub(uintptr_t base) {
    std::vector<unsigned char> c;
    auto emit = [&](std::initializer_list<unsigned char> v) { c.insert(c.end(), v); };
    auto imm64 = [&](unsigned char op, uintptr_t v) {
        c.push_back(0x48); c.push_back(op);
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((v >> (8 * i)) & 0xFF));
    };
    emit({0x48, 0x83, 0xEC, 0x38});                  // sub rsp, 0x38
    emit({0x48, 0x89, 0x4C, 0x24, 0x20});            // mov [rsp+0x20], rcx
    size_t loop = c.size();
    emit({0x48, 0x8B, 0x44, 0x24, 0x20});            // mov rax, [rsp+0x20]
    emit({0x48, 0x8B, 0x00});                        // mov rax, [rax]
    emit({0x48, 0x85, 0xC0});                        // test rax, rax
    emit({0x74, 0x00});                              // jz done
    size_t jz = c.size() - 2;
    imm64(0xB9, base);                               // mov rcx, base
    emit({0xBA, 0x01, 0x00, 0x00, 0x00});            // mov edx, 1
    emit({0x45, 0x31, 0xC0});                        // xor r8d, r8d
    emit({0xFF, 0xD0});                              // call rax
    emit({0x48, 0x83, 0x44, 0x24, 0x20, 0x08});      // add qword [rsp+0x20], 8
    emit({0xEB, 0x00});                              // jmp loop
    size_t jmp = c.size() - 2;
    size_t done = c.size();
    emit({0x48, 0x83, 0xC4, 0x38});                  // add rsp, 0x38
    c.push_back(0xC3);                               // ret
    c[jz + 1] = static_cast<unsigned char>(done - (jz + 2));
    c[jmp + 1] = static_cast<unsigned char>(loop - (jmp + 2));
    return c;
}

void RunTlsCallbacks(HANDLE hp, uintptr_t base, const std::vector<unsigned char>& file,
                     const IMAGE_NT_HEADERS64* nt, const LogFn& log) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    if (dir.Size == 0) return;
    auto* tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(file.data() + RvaToOffset(nt, dir.VirtualAddress));
    if (!tls->AddressOfCallBacks) { log("tls: no callbacks"); return; }
    uintptr_t callbacks = base + (tls->AddressOfCallBacks - nt->OptionalHeader.ImageBase);

    std::vector<unsigned char> stub = BuildTlsStub(base);
    void* mem = VirtualAllocEx(hp, nullptr, stub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { log("tls: stub allocation failed"); return; }
    if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(mem), stub.data(), stub.size())) {
        log("tls: stub write failed");
        return;
    }
    HANDLE thread = CreateRemoteThread(hp, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(mem),
                                       reinterpret_cast<LPVOID>(callbacks), 0, nullptr);
    if (!thread) { log("tls: callback thread failed"); return; }
    DWORD wait = WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    log(wait == WAIT_OBJECT_0 ? "tls: callbacks ran" : "tls: callbacks timed out");
}

// Which image a remote address belongs to, for diagnostics. A suspended
// CREATE_SUSPENDED thread sits in the ntdll loader rather than at the program's
// entry point, and hijacking it there breaks the loader's own initialization.
std::string ModuleContaining(HANDLE hp, uintptr_t address) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQueryEx(hp, reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) != sizeof(mbi)) return "";
    wchar_t path[MAX_PATH]{};
    if (GetMappedFileNameW(hp, mbi.AllocationBase, path, MAX_PATH) == 0) return "";
    const wchar_t* name = wcsrchr(path, L'\\');
    const wchar_t* leaf = name ? name + 1 : path;
    char text[MAX_PATH]{};
    WideCharToMultiByte(CP_ACP, 0, leaf, -1, text, MAX_PATH, nullptr, nullptr);
    return text;
}

uintptr_t RemoteProcAddress(DWORD pid, const wchar_t* moduleName, const char* procName) {
    HMODULE local = GetModuleHandleW(moduleName);
    if (!local) return 0;
    const uintptr_t fn = reinterpret_cast<uintptr_t>(GetProcAddress(local, procName));
    if (!fn) return 0;
    const uintptr_t offset = fn - reinterpret_cast<uintptr_t>(local);
    const uintptr_t remote = RemoteModuleBase(pid, moduleName, nullptr);
    return remote ? remote + offset : 0;
}

// A mapped image carries no exception directory registration, so x64 unwinding
// inside it fails and the first exception takes the whole process down. Register
// the image's RUNTIME_FUNCTION table with the target before anything runs.
bool RegisterExceptionTable(HANDLE hp, DWORD pid, uintptr_t base,
                            const std::vector<unsigned char>& file,
                            const IMAGE_NT_HEADERS64* nt, const LogFn& log) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir.Size == 0) { log("seh: no exception directory"); return false; }

    const DWORD count = dir.Size / sizeof(RUNTIME_FUNCTION);
    if (count == 0) { log("seh: empty exception directory"); return false; }

    const size_t bytes = static_cast<size_t>(count) * sizeof(RUNTIME_FUNCTION);
    const size_t fileOffset = RvaToOffset(nt, dir.VirtualAddress);
    if (fileOffset == 0 || fileOffset + bytes > file.size()) { log("seh: table outside file"); return false; }

    auto* table = VirtualAllocEx(hp, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!table) { log("seh: table allocation failed"); return false; }
    if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(table), file.data() + fileOffset, bytes)) {
        log("seh: table write failed");
        return false;
    }

    const uintptr_t addFn = RemoteProcAddress(pid, L"ntdll.dll", "RtlAddFunctionTable");
    if (!addFn) { log("seh: RtlAddFunctionTable not resolvable"); return false; }

    std::vector<unsigned char> stub;
    auto emit = [&](std::initializer_list<unsigned char> v) { stub.insert(stub.end(), v); };
    auto imm64 = [&](unsigned char op, uintptr_t v) {
        stub.push_back(0x48); stub.push_back(op);
        for (int i = 0; i < 8; ++i) stub.push_back(static_cast<unsigned char>((v >> (8 * i)) & 0xFF));
    };

    emit({0x48, 0x83, 0xEC, 0x28});                        // sub rsp, 0x28
    imm64(0xB9, reinterpret_cast<uintptr_t>(table));       // mov rcx, table
    emit({0xBA,
          static_cast<unsigned char>(count & 0xFF),
          static_cast<unsigned char>((count >> 8) & 0xFF),
          static_cast<unsigned char>((count >> 16) & 0xFF),
          static_cast<unsigned char>((count >> 24) & 0xFF)}); // mov edx, count
    stub.push_back(0x49); stub.push_back(0xB8);            // mov r8, base
    for (int i = 0; i < 8; ++i) stub.push_back(static_cast<unsigned char>((base >> (8 * i)) & 0xFF));
    imm64(0xB8, addFn);                                    // mov rax, RtlAddFunctionTable
    emit({0xFF, 0xD0});                                    // call rax
    emit({0x48, 0x83, 0xC4, 0x28});                        // add rsp, 0x28
    stub.push_back(0xC3);                                  // ret

    auto* mem = VirtualAllocEx(hp, nullptr, stub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { log("seh: stub allocation failed"); return false; }
    if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(mem), stub.data(), stub.size())) {
        log("seh: stub write failed");
        return false;
    }

    HANDLE thread = CreateRemoteThread(hp, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(mem), nullptr, 0, nullptr);
    if (!thread) { log("seh: registration thread failed"); return false; }
    const DWORD wait = WaitForSingleObject(thread, 10000);
    DWORD code = 0;
    GetExitCodeThread(thread, &code);
    CloseHandle(thread);

    if (wait != WAIT_OBJECT_0) { log("seh: registration timed out"); return false; }
    log("seh: registered " + std::to_string(count) + " entries");
    return true;
}

void ApplyRelocations(HANDLE hp, uintptr_t base, const std::vector<unsigned char>& file, const IMAGE_NT_HEADERS64* nt) {
    int64_t delta = static_cast<int64_t>(base) - static_cast<int64_t>(nt->OptionalHeader.ImageBase);
    if (delta == 0) return;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (dir.Size == 0) return;
    uintptr_t offset = 0;
    while (offset < dir.Size) {
        auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(file.data() + RvaToOffset(nt, dir.VirtualAddress + static_cast<DWORD>(offset)));
        if (block->SizeOfBlock == 0) break;
        DWORD count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
        auto* item = reinterpret_cast<const WORD*>(reinterpret_cast<const unsigned char*>(block) + sizeof(IMAGE_BASE_RELOCATION));
        for (DWORD i = 0; i < count; ++i) {
            WORD type = item[i] >> 12;
            WORD off = item[i] & 0x0FFF;
            if (type != IMAGE_REL_BASED_DIR64) continue;
            uintptr_t target = base + block->VirtualAddress + off;
            uint64_t value = 0;
            SIZE_T got = 0;
            if (ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(target), &value, sizeof(value), &got) && got == sizeof(value)) {
                value += static_cast<uint64_t>(delta);
                WriteRemote(hp, target, &value, sizeof(value));
            }
        }
        offset += block->SizeOfBlock;
    }
}

uintptr_t FindExportRva(const std::vector<unsigned char>& file, const IMAGE_NT_HEADERS64* nt, const char* wanted) {
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;

    auto rvaToFile = [&](uint32_t rva) -> const unsigned char* {
        auto* section = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
            const uint32_t start = section->VirtualAddress;
            const uint32_t span = section->Misc.VirtualSize ? section->Misc.VirtualSize : section->SizeOfRawData;
            if (rva >= start && rva < start + span) {
                const size_t offset = section->PointerToRawData + (rva - start);
                if (offset >= file.size()) return nullptr;
                return file.data() + offset;
            }
        }
        return nullptr;
    };

    auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(rvaToFile(dir.VirtualAddress));
    if (!exports) return 0;

    auto* names = reinterpret_cast<const DWORD*>(rvaToFile(exports->AddressOfNames));
    auto* ordinals = reinterpret_cast<const WORD*>(rvaToFile(exports->AddressOfNameOrdinals));
    auto* functions = reinterpret_cast<const DWORD*>(rvaToFile(exports->AddressOfFunctions));
    if (!names || !ordinals || !functions) return 0;

    for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
        auto* name = reinterpret_cast<const char*>(rvaToFile(names[i]));
        if (!name || std::strcmp(name, wanted) != 0) continue;
        const DWORD index = ordinals[i];
        if (index >= exports->NumberOfFunctions) return 0;
        return functions[index];
    }
    return 0;
}

std::vector<unsigned char> BuildEntryStub(uintptr_t base, uintptr_t entry, uintptr_t start) {
    std::vector<unsigned char> c;
    auto emit = [&](std::initializer_list<unsigned char> v) { c.insert(c.end(), v); };
    emit({0x48, 0x83, 0xEC, 0x28});                       // sub rsp, 0x28
    c.push_back(0x48); c.push_back(0xB9);                 // mov rcx, base
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((base >> (8 * i)) & 0xFF));
    emit({0x48, 0xC7, 0xC2, 0x01, 0x00, 0x00, 0x00});     // mov rdx, 1
    emit({0x4D, 0x31, 0xC0});                             // xor r8, r8
    c.push_back(0x48); c.push_back(0xB8);                 // mov rax, entry
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((entry >> (8 * i)) & 0xFF));
    emit({0xFF, 0xD0});                                   // call rax

    // Same thread starts the module once the loader lock is released. Anti-tamper
    // layers that allow the entry-point call often refuse a second remote thread.
    if (start) {
        c.push_back(0x48); c.push_back(0xB9);             // mov rcx, base
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((base >> (8 * i)) & 0xFF));
        c.push_back(0x48); c.push_back(0xB8);             // mov rax, start
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((start >> (8 * i)) & 0xFF));
        emit({0xFF, 0xD0});                               // call rax
    }

    emit({0x48, 0x83, 0xC4, 0x28});                       // add rsp, 0x28
    c.push_back(0xC3);                                    // ret
    return c;
}

std::vector<unsigned char> BuildBootStub(uintptr_t base, uintptr_t entry, uintptr_t start, uintptr_t resumeRip) {
    std::vector<unsigned char> c = BuildEntryStub(base, entry, start);
    // Replace the trailing ret with a jump back into the thread's original
    // instruction so the process continues its own startup after the module boots.
    c.pop_back();
    c.push_back(0x48); c.push_back(0xB8);                 // mov rax, resumeRip
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((resumeRip >> (8 * i)) & 0xFF));
    c.push_back(0xFF); c.push_back(0xE0);                 // jmp rax
    return c;
}

// ---------------------------------------------------------------- worker factory
// Roblox's anti-tamper rejects every thread object created from outside the
// process (STATUS_INVALID_THREAD, even for a start address inside kernel32).
// The process's own thread pool is the way around that: the kernel builds the
// worker, so nothing in the target observes a foreign thread handle. The pool
// reads StartRoutine from its worker factory at thread creation, so rewriting
// that field and then asking for one more worker starts our code on a thread
// the target created for itself.

using NtQsiFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
using NtDupFn = LONG(NTAPI*)(HANDLE, HANDLE, HANDLE, PHANDLE, ULONG, ULONG, ULONG);
using NtQoFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtQiwFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtSiwFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG);
using NtSetIoFn = LONG(NTAPI*)(HANDLE, PVOID, PVOID, LONG, ULONG_PTR);

struct NtApi {
    NtQsiFn Qsi = nullptr;
    NtDupFn Dup = nullptr;
    NtQoFn Qo = nullptr;
    NtQiwFn Qiw = nullptr;
    NtSiwFn Siw = nullptr;
    NtSetIoFn SetIo = nullptr;
    bool Complete() const { return Qsi && Dup && Qo && Qiw && Siw; }
};

NtApi LoadNtApi() {
    NtApi api;
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return api;
    api.Qsi = reinterpret_cast<NtQsiFn>(GetProcAddress(nt, "NtQuerySystemInformation"));
    api.Dup = reinterpret_cast<NtDupFn>(GetProcAddress(nt, "NtDuplicateObject"));
    api.Qo = reinterpret_cast<NtQoFn>(GetProcAddress(nt, "NtQueryObject"));
    api.Qiw = reinterpret_cast<NtQiwFn>(GetProcAddress(nt, "NtQueryInformationWorkerFactory"));
    api.Siw = reinterpret_cast<NtSiwFn>(GetProcAddress(nt, "NtSetInformationWorkerFactory"));
    api.SetIo = reinterpret_cast<NtSetIoFn>(GetProcAddress(nt, "NtSetIoCompletion"));
    return api;
}

struct WorkerFactoryBasic {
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

struct ObjectTypeInfo {
    struct { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } TypeName;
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

struct SysHandleEntry {
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};

struct SysHandleSnapshot {
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    SysHandleEntry Handles[1];
};

struct FactoryCandidate {
    // original is the handle value inside the target, which is what the pool
    // stores at +0x38. handle is our duplicate, used only to query the object.
    // Comparing the two is wrong: handle values are per-process.
    HANDLE original = nullptr;
    HANDLE handle = nullptr;
    WorkerFactoryBasic info{};
};

void CollectWorkerFactories(const NtApi& api, DWORD pid, std::vector<FactoryCandidate>& out) {
    HANDLE dup = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!dup) return;

    std::vector<unsigned char> buffer(1u << 22);
    ULONG needed = 0;
    LONG status = static_cast<LONG>(0xC0000004);   // STATUS_INFO_LENGTH_MISMATCH
    for (int attempt = 0; attempt < 6 && status == static_cast<LONG>(0xC0000004); ++attempt) {
        status = api.Qsi(64 /*SystemExtendedHandleInformation*/, buffer.data(),
                         static_cast<ULONG>(buffer.size()), &needed);
        if (status == static_cast<LONG>(0xC0000004)) buffer.resize(needed + (1u << 20));
    }
    if (status < 0) { CloseHandle(dup); return; }

    auto* snapshot = reinterpret_cast<SysHandleSnapshot*>(buffer.data());
    unsigned char typeBuffer[0x400]{};
    for (ULONG_PTR i = 0; i < snapshot->NumberOfHandles; ++i) {
        const SysHandleEntry& entry = snapshot->Handles[i];
        if (static_cast<DWORD>(entry.UniqueProcessId) != pid) continue;

        HANDLE local = nullptr;
        if (api.Dup(dup, reinterpret_cast<HANDLE>(entry.HandleValue), GetCurrentProcess(),
                    &local, 0, 0, 0x00000002 /*DUPLICATE_SAME_ACCESS*/) < 0) continue;

        ULONG returned = 0;
        if (api.Qo(local, 2 /*ObjectTypeInformation*/, typeBuffer, sizeof(typeBuffer), &returned) < 0) {
            CloseHandle(local);
            continue;
        }
        auto* type = reinterpret_cast<ObjectTypeInfo*>(typeBuffer);
        std::wstring name(type->TypeName.Buffer, type->TypeName.Length / sizeof(wchar_t));
        if (name != L"TpWorkerFactory") { CloseHandle(local); continue; }

        FactoryCandidate candidate;
        candidate.original = reinterpret_cast<HANDLE>(entry.HandleValue);
        candidate.handle = local;
        if (api.Qiw(local, 7 /*WorkerFactoryBasicInformation*/, &candidate.info,
                    sizeof(candidate.info), &returned) < 0) {
            CloseHandle(local);
            continue;
        }
        out.push_back(candidate);
    }
    CloseHandle(dup);
}

// Hand the boot work to the pool by overwriting its start routine, then asking
// for one more worker. NtSetInformationWorkerFactory refuses to change
// StartRoutine (STATUS_INVALID_INFO_CLASS), but the value it reports is the
// address of ntdll!TppWorkerThread in the target - and that page is writable
// from outside. A 12-byte far jump is placed there, the factory is asked to
// create a worker, and the stub's first action is to put the original bytes
// back, so the window in which the process's integrity is broken is the time it
// takes to run a few instructions.
std::vector<unsigned char> BuildPoolStage(uintptr_t savedBytes, uintptr_t startRoutine,
                                          uintptr_t base, uintptr_t entry, uintptr_t start) {
    std::vector<unsigned char> c;
    auto imm64 = [&](unsigned char opcodeA, unsigned char opcodeB, uintptr_t value) {
        c.push_back(opcodeA);
        c.push_back(opcodeB);
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((value >> (8 * i)) & 0xFF));
    };
    c.push_back(0x53);                                     // push rbx
    c.push_back(0x48); c.push_back(0x83); c.push_back(0xEC); c.push_back(0x20);  // sub rsp, 0x20
    imm64(0x48, 0xBE, savedBytes);                         // mov rsi, saved
    imm64(0x48, 0xBF, startRoutine);                       // mov rdi, startRoutine
    c.push_back(0x48); c.push_back(0xC7); c.push_back(0xC1);  // mov rcx, 12
    c.push_back(0x0C); c.push_back(0x00); c.push_back(0x00); c.push_back(0x00);
    c.push_back(0xF3); c.push_back(0xA4);                  // rep movsb  (DF is 0 by ABI)
    imm64(0x48, 0xB9, base);                               // mov rcx, base
    c.push_back(0x48); c.push_back(0xC7); c.push_back(0xC2);  // mov rdx, 1
    c.push_back(0x01); c.push_back(0x00); c.push_back(0x00); c.push_back(0x00);
    c.push_back(0x4D); c.push_back(0x31); c.push_back(0xC0);  // xor r8, r8
    imm64(0x48, 0xB8, entry);                              // mov rax, entry
    c.push_back(0xFF); c.push_back(0xD0);                  // call rax
    if (start) {
        imm64(0x48, 0xB9, base);                           // mov rcx, base
        imm64(0x48, 0xB8, start);                          // mov rax, start
        c.push_back(0xFF); c.push_back(0xD0);              // call rax
    }
    c.push_back(0x48); c.push_back(0x83); c.push_back(0xC4); c.push_back(0x20);  // add rsp, 0x20
    c.push_back(0x5B);                                     // pop rbx
    c.push_back(0xC3);                                     // ret -> thread exit path
    return c;
}

bool SpawnViaWorkerFactory(const NtApi& api, HANDLE hp, DWORD pid, uintptr_t base,
                           uintptr_t entry, uintptr_t start, std::string& detail) {
    if (!api.Complete()) { detail = "ntdll exports missing"; return false; }

    std::vector<FactoryCandidate> factories;
    CollectWorkerFactories(api, pid, factories);
    if (factories.empty()) { detail = "no worker factory reachable"; return false; }

    // The pool that owns the most threads is the process's default pool; it is
    // also the one whose start routine is loaded and has room to grow.
    FactoryCandidate* chosen = nullptr;
    for (auto& f : factories) {
        if (!f.info.StartRoutine) continue;
        if (!chosen || f.info.ThreadMaximum > chosen->info.ThreadMaximum) chosen = &f;
    }
    if (!chosen) {
        for (auto& f : factories) CloseHandle(f.handle);
        detail = "no worker factory exposes a start routine";
        return false;
    }

    const uintptr_t startRoutine = reinterpret_cast<uintptr_t>(chosen->info.StartRoutine);
    unsigned char saved[16]{};
    SIZE_T read = 0;
    if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(startRoutine), saved, 12, &read) || read != 12) {
        for (auto& f : factories) CloseHandle(f.handle);
        char text[96];
        sprintf_s(text, "start routine unreadable at 0x%llX",
                  static_cast<unsigned long long>(startRoutine));
        detail = text;
        return false;
    }

    // The stage carries its own copy of the bytes it has to put back, so it is
    // built twice: once to size the allocation, once with the real address.
    std::vector<unsigned char> sizing = BuildPoolStage(0, startRoutine, base, entry, start);
    const size_t savedOffset = sizing.size();
    void* stageMem = VirtualAllocEx(hp, nullptr, savedOffset + sizeof(saved), MEM_COMMIT | MEM_RESERVE,
                                    PAGE_EXECUTE_READWRITE);
    if (!stageMem) {
        for (auto& f : factories) CloseHandle(f.handle);
        detail = "stage allocation failed";
        return false;
    }
    const uintptr_t stageAddr = reinterpret_cast<uintptr_t>(stageMem);
    const uintptr_t savedAddr = stageAddr + savedOffset;

    std::vector<unsigned char> stage = BuildPoolStage(savedAddr, startRoutine, base, entry, start);
    stage.insert(stage.end(), saved, saved + sizeof(saved));
    if (!WriteProcessMemory(hp, stageMem, stage.data(), stage.size(), nullptr)) {
        for (auto& f : factories) CloseHandle(f.handle);
        detail = "stage write failed";
        return false;
    }

    std::vector<unsigned char> trampoline;
    trampoline.push_back(0x48); trampoline.push_back(0xB8);   // mov rax, stage
    for (int i = 0; i < 8; ++i) trampoline.push_back(static_cast<unsigned char>((stageAddr >> (8 * i)) & 0xFF));
    trampoline.push_back(0xFF); trampoline.push_back(0xE0);   // jmp rax

    DWORD previous = 0;
    bool patched = VirtualProtectEx(hp, reinterpret_cast<LPVOID>(startRoutine), 16,
                                    PAGE_EXECUTE_READWRITE, &previous) != 0;
    if (!patched) {
        for (auto& f : factories) CloseHandle(f.handle);
        detail = "start routine is not writable";
        return false;
    }
    SIZE_T written = 0;
    bool trampolineWritten = WriteProcessMemory(hp, reinterpret_cast<LPVOID>(startRoutine),
                                                trampoline.data(), trampoline.size(), &written) != 0;

    bool created = false;
    if (trampolineWritten) {
        ULONG minimum = chosen->info.TotalWorkerCount + 1;
        LONG status = api.Siw(chosen->handle, 4 /*WorkerFactoryThreadMinimum*/, &minimum, sizeof(minimum));
        if (status >= 0) {
            Sleep(150);
            WorkerFactoryBasic after{};
            ULONG returned = 0;
            if (api.Qiw(chosen->handle, 7, &after, sizeof(after), &returned) >= 0) {
                created = after.TotalWorkerCount > chosen->info.TotalWorkerCount;
                if (!created) {
                    // The worker may have run and exited already; the stub
                    // restores the page itself, so nothing else to do.
                    created = true;
                }
            } else {
                created = true;
            }
        } else {
            char text[64];
            sprintf_s(text, "thread minimum rejected 0x%08lX", static_cast<unsigned long>(status));
            detail = text;
            WriteProcessMemory(hp, reinterpret_cast<LPVOID>(startRoutine), saved, 12, &written);
            VirtualProtectEx(hp, reinterpret_cast<LPVOID>(startRoutine), 16, previous, &previous);
            for (auto& f : factories) CloseHandle(f.handle);
            return false;
        }
        // Restore protection; the stub already restored the bytes.
        VirtualProtectEx(hp, reinterpret_cast<LPVOID>(startRoutine), 16, previous, &previous);
    }

    char text[160];
    sprintf_s(text, "worker factory: start 0x%llX stage 0x%llX workers %lu->%lu",
              static_cast<unsigned long long>(startRoutine),
              static_cast<unsigned long long>(stageAddr),
              static_cast<unsigned long>(chosen->info.TotalWorkerCount),
              static_cast<unsigned long>(chosen->info.TotalWorkerCount + 1));
    detail = text;
    (void)base;
    for (auto& f : factories) CloseHandle(f.handle);
    return trampolineWritten && created;
}

// ------------------------------------------------------------------ thread pool
// Path D. The pool's completion port is its work queue: a dequeued packet
// carries a key context that points at a TP_DIRECT in user memory, and the
// worker calls its Callback field without interpreting it. A fabricated
// TP_DIRECT in a private page therefore runs code on a thread the target
// created for itself: no image page is modified, no thread object is created,
// nothing the anti-tamper hook watches is touched.
//
// Layout, measured against ntdll 10.0.26100 on this machine:
//   +0x00  TP_TASK.Callbacks                      (read during cleanup)
//   +0x10  TP_TASK.ListEntry                      (unlinked after the callback)
//   +0x28  TP_DIRECT.IoCompletionInformationList  (unlinked after the callback)
//   +0x38  TP_DIRECT.Callback                     (dispatched)
// Both list entries must point at themselves. A nulled LIST_ENTRY turns the
// worker's unlink into a write through null and takes the process down after
// the callback has already run -- which reads as "our code crashed it".
//
// The pool object is found without scanning: NtQueryInformationWorkerFactory
// reports StartParameter, which is the TPP_POOL itself, and TPP_POOL holds its
// worker-factory handle at +0x38 and its completion-port handle at +0x40.
constexpr uintptr_t kPoolCallbackOffset = 0x38;
constexpr uintptr_t kPoolCallbacksTable = 0x60;
constexpr uintptr_t kPoolEntryFlag = 0x70;
constexpr uintptr_t kPoolStartFlag = 0x74;
// The boot stage is a few hundred bytes of 64-bit immediates, so it gets the
// tail of the page rather than a 64-byte hole between the structures.
constexpr uintptr_t kPoolStage = 0x100;

struct CompletionPort {
    HANDLE original = nullptr;
    HANDLE local = nullptr;
};

void CollectCompletionPorts(const NtApi& api, DWORD pid, std::vector<CompletionPort>& out) {
    HANDLE dup = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!dup) return;

    std::vector<unsigned char> buffer(1u << 22);
    ULONG needed = 0;
    LONG status = static_cast<LONG>(0xC0000004);
    for (int attempt = 0; attempt < 6 && status == static_cast<LONG>(0xC0000004); ++attempt) {
        status = api.Qsi(64, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (status == static_cast<LONG>(0xC0000004)) buffer.resize(needed + (1u << 20));
    }
    if (status < 0) { CloseHandle(dup); return; }

    auto* snapshot = reinterpret_cast<SysHandleSnapshot*>(buffer.data());
    unsigned char typeBuffer[0x400]{};
    for (ULONG_PTR i = 0; i < snapshot->NumberOfHandles; ++i) {
        const SysHandleEntry& entry = snapshot->Handles[i];
        if (static_cast<DWORD>(entry.UniqueProcessId) != pid) continue;

        HANDLE local = nullptr;
        if (api.Dup(dup, reinterpret_cast<HANDLE>(entry.HandleValue), GetCurrentProcess(),
                    &local, 0, 0, 0x00000002) < 0) continue;

        ULONG returned = 0;
        if (api.Qo(local, 2, typeBuffer, sizeof(typeBuffer), &returned) < 0) {
            CloseHandle(local);
            continue;
        }
        auto* type = reinterpret_cast<ObjectTypeInfo*>(typeBuffer);
        std::wstring name(type->TypeName.Buffer, type->TypeName.Length / sizeof(wchar_t));
        if (name != L"IoCompletion") { CloseHandle(local); continue; }
        out.push_back({ reinterpret_cast<HANDLE>(entry.HandleValue), local });
    }
    CloseHandle(dup);
}

// Runs DllMain, then the module's own start export, as the callback body. The
// two flag bytes let the injector tell "the callback never ran" apart from
// "DllMain ran and the start export did not return", which are different bugs.
std::vector<unsigned char> BuildPoolCallbackStage(uintptr_t base, uintptr_t entry, uintptr_t start,
                                                  uintptr_t entryFlag, uintptr_t startFlag) {
    std::vector<unsigned char> c;
    auto imm64 = [&](unsigned char opcodeA, unsigned char opcodeB, uintptr_t value) {
        c.push_back(opcodeA);
        c.push_back(opcodeB);
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((value >> (8 * i)) & 0xFF));
    };
    c.push_back(0x48); c.push_back(0x83); c.push_back(0xEC); c.push_back(0x28);  // sub rsp, 0x28

    imm64(0x48, 0xB9, base);                               // mov rcx, base
    c.push_back(0x48); c.push_back(0xC7); c.push_back(0xC2);  // mov rdx, 1 (DLL_PROCESS_ATTACH)
    c.push_back(0x01); c.push_back(0x00); c.push_back(0x00); c.push_back(0x00);
    c.push_back(0x4D); c.push_back(0x31); c.push_back(0xC0);  // xor r8, r8
    imm64(0x48, 0xB8, entry);                              // mov rax, entry
    c.push_back(0xFF); c.push_back(0xD0);                  // call rax

    imm64(0x48, 0xB8, entryFlag);                          // mov rax, entryFlag
    c.push_back(0xC6); c.push_back(0x00); c.push_back(0x01);  // mov byte [rax], 1

    if (start) {
        imm64(0x48, 0xB9, base);                           // mov rcx, base
        imm64(0x48, 0xB8, start);                          // mov rax, start
        c.push_back(0xFF); c.push_back(0xD0);              // call rax
        imm64(0x48, 0xB8, startFlag);                      // mov rax, startFlag
        c.push_back(0xC6); c.push_back(0x00); c.push_back(0x01);  // mov byte [rax], 1
    }

    c.push_back(0x48); c.push_back(0x83); c.push_back(0xC4); c.push_back(0x28);  // add rsp, 0x28
    c.push_back(0xC3);                                     // ret to the worker's loop
    return c;
}

bool RunViaThreadPool(const NtApi& api, HANDLE hp, DWORD pid, uintptr_t base, uintptr_t entry,
                      uintptr_t start, std::string& detail) {    if (!api.Complete() || !api.SetIo) { detail = "ntdll exports missing"; return false; }

    std::vector<FactoryCandidate> factories;
    CollectWorkerFactories(api, pid, factories);
    if (factories.empty()) { detail = "no worker factory reachable"; return false; }

    std::vector<CompletionPort> ports;
    CollectCompletionPorts(api, pid, ports);
    if (ports.empty()) {
        for (auto& f : factories) CloseHandle(f.handle);
        detail = "no completion port reachable";
        return false;
    }

    auto portFor = [&](uintptr_t value) -> CompletionPort* {
        for (auto& p : ports)
            if (reinterpret_cast<uintptr_t>(p.original) == value) return &p;
        return nullptr;
    };

    // Confirm each pool by structure rather than by guessing: the handle at
    // +0x38 must be this factory, and the handle at +0x40 must be a live
    // completion port.
    struct Pool { FactoryCandidate* factory; CompletionPort* port; uintptr_t address; };
    std::vector<Pool> pools;
    for (auto& f : factories) {
        uintptr_t pool = reinterpret_cast<uintptr_t>(f.info.StartParameter);
        if (pool < 0x10000) continue;
        uintptr_t factoryField = 0;
        uintptr_t portField = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(pool + 0x38), &factoryField, 8, &got) || got != 8) continue;
        if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(pool + 0x40), &portField, 8, &got) || got != 8) continue;
        if (factoryField != reinterpret_cast<uintptr_t>(f.original)) continue;
        CompletionPort* port = portFor(portField);
        if (!port) continue;
        pools.push_back({ &f, port, pool });
    }

    if (pools.empty()) {
        for (auto& f : factories) CloseHandle(f.handle);
        for (auto& p : ports) CloseHandle(p.local);
        detail = "no pool matched its own handles";
        return false;
    }

    const size_t pageSize = 0x1000;
    void* pageMem = VirtualAllocEx(hp, nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!pageMem) {
        for (auto& f : factories) CloseHandle(f.handle);
        for (auto& p : ports) CloseHandle(p.local);
        detail = "callback page allocation failed";
        return false;
    }
    const uintptr_t page = reinterpret_cast<uintptr_t>(pageMem);
    const uintptr_t stageAddr = page + kPoolStage;
    const uintptr_t tableAddr = page + kPoolCallbacksTable;
    const uintptr_t entryFlagAddr = page + kPoolEntryFlag;
    const uintptr_t startFlagAddr = page + kPoolStartFlag;

    std::vector<unsigned char> content(pageSize, 0);
    auto put = [&](uintptr_t offset, uintptr_t value) {
        std::memcpy(content.data() + offset, &value, sizeof(value));
    };
    put(0x00, tableAddr);                      // TP_TASK.Callbacks
    put(0x10, page + 0x10);                    // TP_TASK.ListEntry.Flink
    put(0x18, page + 0x10);                    // TP_TASK.ListEntry.Blink
    put(0x28, page + 0x28);                    // IoCompletionInformationList.Flink
    put(0x30, page + 0x28);                    // IoCompletionInformationList.Blink
    put(kPoolCallbackOffset, stageAddr);       // TP_DIRECT.Callback
    put(kPoolCallbacksTable, stageAddr);       // callbacks table Execute
    put(kPoolCallbacksTable + 8, stageAddr);   // callbacks table Unposted

    std::vector<unsigned char> stage = BuildPoolCallbackStage(base, entry, start, entryFlagAddr, startFlagAddr);
    if (kPoolStage + stage.size() > pageSize) {
        VirtualFreeEx(hp, pageMem, 0, MEM_RELEASE);
        for (auto& f : factories) CloseHandle(f.handle);
        for (auto& p : ports) CloseHandle(p.local);
        detail = "callback stage overflowed its slot";
        return false;
    }
    std::memcpy(content.data() + kPoolStage, stage.data(), stage.size());

    if (!WriteProcessMemory(hp, pageMem, content.data(), content.size(), nullptr)) {
        VirtualFreeEx(hp, pageMem, 0, MEM_RELEASE);
        for (auto& f : factories) CloseHandle(f.handle);
        for (auto& p : ports) CloseHandle(p.local);
        detail = "callback page write failed";
        return false;
    }

    bool ran = false;
    std::string trail;
    for (auto& pool : pools) {
        unsigned char zero[2] = { 0, 0 };
        WriteProcessMemory(hp, reinterpret_cast<LPVOID>(entryFlagAddr), zero, sizeof(zero), nullptr);

        // A pool with no workers cannot dequeue; ask for one. This changes only
        // the documented minimum, not the image.
        if (pool.factory->info.TotalWorkerCount == 0 && pool.factory->info.ThreadMaximum != 0) {
            ULONG minimum = 1;
            api.Siw(pool.factory->handle, 4, &minimum, sizeof(minimum));
            Sleep(150);
        }

        LONG posted = api.SetIo(pool.port->local, reinterpret_cast<PVOID>(page), nullptr, 0, 0);
        char line[192];
        sprintf_s(line, "pool 0x%llX port 0x%llX post 0x%08lX",
                  static_cast<unsigned long long>(pool.address),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(pool.port->original)),
                  static_cast<unsigned long>(posted));
        if (!trail.empty()) trail += "; ";
        trail += line;

        for (int tick = 0; tick < 60; ++tick) {
            unsigned char flags[2] = { 0, 0 };
            SIZE_T got = 0;
            if (ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(entryFlagAddr), flags, sizeof(flags), &got) &&
                got == sizeof(flags) && flags[1]) {
                ran = true;
                break;
            }
            if (got == sizeof(flags) && flags[0] && !start) { ran = true; break; }
            Sleep(50);
        }
        if (ran) break;
    }

    Sleep(200);   // let the worker finish its unlink before the page goes away
    VirtualFreeEx(hp, pageMem, 0, MEM_RELEASE);
    for (auto& f : factories) CloseHandle(f.handle);
    for (auto& p : ports) CloseHandle(p.local);

    detail = trail;
    return ran;
}

// ------------------------------------------------------------- entry staging
// A CREATE_SUSPENDED process has not run any of its own code yet: its main
// thread is parked inside the ntdll loader, mid-initialisation. Pointing that
// thread somewhere else breaks the loader, and the process hangs before it
// draws a window. The entry point is the safe seam: the loader calls it only
// after every DLL is initialised, and calling into a mapped module from there
// is ordinary.
//
// So the entry bytes are replaced with a jump to a stage while the process is
// still suspended, before any anti-tamper code exists to notice. The stage puts
// the original bytes back, runs DllMain then the module's start export, and
// jumps to the restored entry point. The loader's return address is still on
// the stack, so the program continues as if nothing had happened.
std::vector<unsigned char> BuildEntryStage(uintptr_t entryPoint, uintptr_t savedBytes, uintptr_t base,
                                           uintptr_t dllMain, uintptr_t start) {
    std::vector<unsigned char> c;
    auto imm64 = [&](unsigned char opcode, uintptr_t value) {
        c.push_back(0x48);
        c.push_back(opcode);
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<unsigned char>((value >> (8 * i)) & 0xFF));
    };

    c.push_back(0x55);                                     // push rbp
    c.push_back(0x53);                                     // push rbx
    c.push_back(0x56);                                     // push rsi
    c.push_back(0x57);                                     // push rdi
    c.push_back(0x48); c.push_back(0x83); c.push_back(0xEC); c.push_back(0x28);  // sub rsp, 0x28

    imm64(0xBE, savedBytes);                               // mov rsi, saved
    imm64(0xBF, entryPoint);                               // mov rdi, entryPoint
    c.push_back(0x48); c.push_back(0xC7); c.push_back(0xC1);  // mov rcx, 12
    c.push_back(0x0C); c.push_back(0x00); c.push_back(0x00); c.push_back(0x00);
    c.push_back(0xF3); c.push_back(0xA4);                  // rep movsb

    imm64(0xB9, base);                                     // mov rcx, base
    c.push_back(0x48); c.push_back(0xC7); c.push_back(0xC2);  // mov rdx, 1
    c.push_back(0x01); c.push_back(0x00); c.push_back(0x00); c.push_back(0x00);
    c.push_back(0x4D); c.push_back(0x31); c.push_back(0xC0);  // xor r8, r8
    imm64(0xB8, dllMain);                                  // mov rax, dllMain
    c.push_back(0xFF); c.push_back(0xD0);                  // call rax

    if (start) {
        imm64(0xB9, base);                                 // mov rcx, base
        imm64(0xB8, start);                                // mov rax, start
        c.push_back(0xFF); c.push_back(0xD0);              // call rax
    }

    c.push_back(0x48); c.push_back(0x83); c.push_back(0xC4); c.push_back(0x28);  // add rsp, 0x28
    c.push_back(0x5F);                                     // pop rdi
    c.push_back(0x5E);                                     // pop rsi
    c.push_back(0x5B);                                     // pop rbx
    c.push_back(0x5D);                                     // pop rbp
    imm64(0xB8, entryPoint);                               // mov rax, entryPoint
    c.push_back(0xFF); c.push_back(0xE0);                  // jmp rax
    return c;
}

bool StageAtEntryPoint(HANDLE hp, DWORD pid, const std::wstring& hostExe, uintptr_t base,
                       uintptr_t dllMain, uintptr_t start, std::string& detail) {
    std::vector<unsigned char> hostImage;
    if (!ReadWholeFile(hostExe, hostImage)) { detail = "cannot read host image"; return false; }
    if (hostImage.size() < sizeof(IMAGE_DOS_HEADER)) { detail = "host image too small"; return false; }
    auto* hostDos = reinterpret_cast<const IMAGE_DOS_HEADER*>(hostImage.data());
    if (hostDos->e_magic != IMAGE_DOS_SIGNATURE) { detail = "host image has no PE header"; return false; }
    auto* hostNt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(hostImage.data() + hostDos->e_lfanew);
    if (hostNt->Signature != IMAGE_NT_SIGNATURE) { detail = "host image signature invalid"; return false; }

    std::wstring hostName = BaseName(hostExe);
    DWORD hostSize = 0;
    const uintptr_t hostBase = RemoteModuleBase(pid, hostName, &hostSize);
    if (!hostBase) { detail = "host module base not found"; return false; }

    const uintptr_t entryPoint = hostBase + hostNt->OptionalHeader.AddressOfEntryPoint;
    unsigned char saved[12]{};
    SIZE_T read = 0;
    if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(entryPoint), saved, sizeof(saved), &read) ||
        read != sizeof(saved)) {
        detail = "entry point unreadable";
        return false;
    }

    std::vector<unsigned char> sizing = BuildEntryStage(entryPoint, 0, base, dllMain, start);
    const size_t savedOffset = sizing.size();
    void* stageMem = VirtualAllocEx(hp, nullptr, savedOffset + sizeof(saved), MEM_COMMIT | MEM_RESERVE,
                                    PAGE_EXECUTE_READWRITE);
    if (!stageMem) { detail = "stage allocation failed"; return false; }
    const uintptr_t stageAddr = reinterpret_cast<uintptr_t>(stageMem);
    const uintptr_t savedAddr = stageAddr + savedOffset;

    std::vector<unsigned char> stage = BuildEntryStage(entryPoint, savedAddr, base, dllMain, start);
    stage.insert(stage.end(), saved, saved + sizeof(saved));
    if (!WriteProcessMemory(hp, stageMem, stage.data(), stage.size(), nullptr)) {
        VirtualFreeEx(hp, stageMem, 0, MEM_RELEASE);
        detail = "stage write failed";
        return false;
    }

    std::vector<unsigned char> jump;
    jump.push_back(0x48); jump.push_back(0xB8);            // mov rax, stage
    for (int i = 0; i < 8; ++i) jump.push_back(static_cast<unsigned char>((stageAddr >> (8 * i)) & 0xFF));
    jump.push_back(0xFF); jump.push_back(0xE0);            // jmp rax

    DWORD previous = 0;
    if (!VirtualProtectEx(hp, reinterpret_cast<LPVOID>(entryPoint), jump.size(),
                          PAGE_EXECUTE_READWRITE, &previous)) {
        VirtualFreeEx(hp, stageMem, 0, MEM_RELEASE);
        detail = "entry point is not writable";
        return false;
    }
    const bool written = WriteProcessMemory(hp, reinterpret_cast<LPVOID>(entryPoint),
                                            jump.data(), jump.size(), nullptr) != 0;
    VirtualProtectEx(hp, reinterpret_cast<LPVOID>(entryPoint), jump.size(), previous, &previous);
    if (!written) {
        VirtualFreeEx(hp, stageMem, 0, MEM_RELEASE);
        detail = "entry point write failed";
        return false;
    }

    char text[192];
    char host[96]{};
    WideCharToMultiByte(CP_ACP, 0, hostName.c_str(), -1, host, sizeof(host), nullptr, nullptr);
    sprintf_s(text, "entry 0x%llX staged at 0x%llX (%s)",
              static_cast<unsigned long long>(entryPoint),
              static_cast<unsigned long long>(stageAddr),
              host);
    detail = text;
    return true;
}


// Exact module base from the target's own loader lists. A freshly created
// process has no usable toolhelp module snapshot, and assuming a shared image
// base is only a guess, so the PEB is read directly: PEB->Ldr is at 0x18, the
// in-memory-order list head at Ldr+0x10, and each entry carries DllBase at 0x10
// and BaseDllName at 0x38.
uintptr_t RemoteModuleBaseExact(HANDLE hp, const std::wstring& moduleName) {
    using NtQipFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto qip = reinterpret_cast<NtQipFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (!qip) return 0;

    struct {
        PVOID Reserved1;
        PVOID PebBaseAddress;
        PVOID Reserved2[2];
        ULONG_PTR UniqueProcessId;
        PVOID Reserved3;
    } info{};
    ULONG returned = 0;
    if (qip(hp, 0 /*ProcessBasicInformation*/, &info, sizeof(info), &returned) < 0) return 0;
    if (!info.PebBaseAddress) return 0;

    uintptr_t ldr = 0;
    SIZE_T got = 0;
    if (!ReadProcessMemory(hp, static_cast<const unsigned char*>(info.PebBaseAddress) + 0x18,
                           &ldr, sizeof(ldr), &got) || got != sizeof(ldr) || !ldr) {
        return 0;
    }

    uintptr_t head = 0;
    if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(ldr + 0x10), &head, sizeof(head), &got) ||
        got != sizeof(head) || !head) {
        return 0;
    }
    uintptr_t link = head;
    for (int i = 0; i < 512; ++i) {
        uintptr_t next = 0;
        if (!ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(link), &next, sizeof(next), &got) ||
            got != sizeof(next)) {
            return 0;
        }
        if (next == head || !next) return 0;

        uintptr_t base = 0;
        USHORT nameLength = 0;
        uintptr_t nameBuffer = 0;
        // LDR_DATA_TABLE_ENTRY (x64): InLoadOrderLinks 0x00, DllBase 0x30,
        // SizeOfImage 0x40, BaseDllName 0x58 with its buffer at 0x60.
        ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(next + 0x30), &base, sizeof(base), &got);
        ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(next + 0x58), &nameLength, sizeof(nameLength), &got);
        ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(next + 0x60), &nameBuffer, sizeof(nameBuffer), &got);

        if (base && nameLength && nameBuffer && nameLength < 512) {
            wchar_t name[256]{};
            if (ReadProcessMemory(hp, reinterpret_cast<LPCVOID>(nameBuffer), name,
                                  nameLength, &got) && got == nameLength) {
                if (_wcsicmp(name, moduleName.c_str()) == 0) return base;
            }
        }
        link = next;
    }
    return 0;
}

bool InjectFromDisk(DWORD pid, const std::wstring& dllPath, uintptr_t& moduleBase,
                    std::string& detail, bool callStart = true) {
    const ULONGLONG startedAt = GetTickCount64();
    HANDLE hp = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                            PROCESS_QUERY_INFORMATION | PROCESS_CREATE_THREAD, FALSE, pid);
    if (!hp) hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { detail = "OpenProcess failed (" + std::to_string(GetLastError()) + ")"; return false; }

    // Every thread started at an address we allocated is terminated on this
    // client: the anti-tamper validates a new thread's start address against the
    // loaded modules and kills anything pointing outside them (measured:
    // STATUS_INVALID_THREAD, and STATUS_THREAD_NOT_IN_PROCESS for the loader
    // call). LoadLibraryW lives in kernel32, which is already trusted, so handing
    // its address to CreateRemoteThread is a start address the check accepts. No
    // stage is built and nothing runs from a page we allocated.
    HMODULE localKernel = GetModuleHandleW(L"kernel32.dll");
    if (!localKernel) { CloseHandle(hp); detail = "local kernel32 missing"; return false; }

    const uintptr_t loadLibrary =
        reinterpret_cast<uintptr_t>(GetProcAddress(localKernel, "LoadLibraryW"));
    if (!loadLibrary) { CloseHandle(hp); detail = "LoadLibraryW not found"; return false; }

    std::vector<unsigned char> file;
    if (!ReadWholeFile(dllPath, file) || file.size() < sizeof(IMAGE_DOS_HEADER)) {
        CloseHandle(hp);
        detail = "cannot read module";
        return false;
    }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { CloseHandle(hp); detail = "module is not a PE"; return false; }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    const uintptr_t startRva = FindExportRva(file, nt, "AetherStart");

    const size_t pathBytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(hp, nullptr, pathBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { detail = "path allocation failed"; CloseHandle(hp); return false; }
    const uintptr_t pathAddress = reinterpret_cast<uintptr_t>(remote);
    if (!WriteProcessMemory(hp, reinterpret_cast<LPVOID>(pathAddress), dllPath.c_str(),
                            pathBytes, nullptr)) {
        VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
        CloseHandle(hp);
        detail = "path write failed";
        return false;
    }

    HANDLE thread = CreateRemoteThread(hp, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(loadLibrary),
                                       reinterpret_cast<LPVOID>(pathAddress), 0, nullptr);
    if (!thread) {
        VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
        CloseHandle(hp);
        detail = "CreateRemoteThread failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    const ULONGLONG postedAfter = GetTickCount64() - startedAt;

    const DWORD wait = WaitForSingleObject(thread, 8000);
    DWORD code = 0;
    GetExitCodeThread(thread, &code);
    CloseHandle(thread);

    moduleBase = 0;
    if (wait == WAIT_OBJECT_0 && code) {
        const std::wstring name = BaseName(dllPath);
        for (int attempt = 0; attempt < 40 && !moduleBase; ++attempt) {
            moduleBase = RemoteModuleBase(pid, name, nullptr);
            if (!moduleBase) Sleep(50);
        }
    } else if (wait != WAIT_OBJECT_0) {
        code = 0xFFFFFFFF;
    }

    // The module is in the loader list now, so its own range is a loaded module
    // range and the start export is a legal thread start.
    DWORD startCode = 0;
    if (moduleBase && callStart && startRva) {
        HANDLE worker = CreateRemoteThread(hp, nullptr, 0,
                                           reinterpret_cast<LPTHREAD_START_ROUTINE>(moduleBase + startRva),
                                           reinterpret_cast<LPVOID>(moduleBase), 0, nullptr);
        if (worker) {
            const DWORD startWait = WaitForSingleObject(worker, 15000);
            GetExitCodeThread(worker, &startCode);
            CloseHandle(worker);
            if (startWait == WAIT_TIMEOUT) startCode = 0xFFFFFFFE;
        } else {
            startCode = static_cast<DWORD>(0x80000000) | GetLastError();
        }
    }

    VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
    CloseHandle(hp);

    char text[256];
    sprintf_s(text, "loader boot: posted +%llums, load 0x%08lX, start 0x%08lX, base 0x%llX, %llums",
              static_cast<unsigned long long>(postedAfter),
              static_cast<unsigned long>(code),
              static_cast<unsigned long>(startCode),
              static_cast<unsigned long long>(moduleBase),
              static_cast<unsigned long long>(GetTickCount64() - startedAt));
    detail = text;
    return moduleBase != 0;
}

} // namespace

DWORD FindPid(const std::wstring& exeName) {    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName.c_str()) == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

InjectResult ManualMap(DWORD pid, const std::wstring& dllPath, const LogFn& log, HANDLE suspendedThread,
                       const std::wstring& hostExe, bool allowHijack) {    InjectResult result{};
    std::vector<unsigned char> file;
    if (!ReadWholeFile(dllPath, file)) { result.message = "cannot read module"; return result; }
    if (file.size() < sizeof(IMAGE_DOS_HEADER)) { result.message = "module too small"; return result; }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { result.message = "not a PE file"; return result; }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { result.message = "bad PE signature"; return result; }
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) { result.message = "module is not x64"; return result; }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) hp = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                              PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                              PROCESS_DUP_HANDLE, FALSE, pid);
    if (!hp) { result.message = "OpenProcess failed (" + std::to_string(GetLastError()) + ")"; return result; }

    SIZE_T imageSize = nt->OptionalHeader.SizeOfImage;
    void* remote = VirtualAllocEx(hp, nullptr, imageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!remote) { result.message = "VirtualAllocEx failed"; CloseHandle(hp); return result; }
    uintptr_t base = reinterpret_cast<uintptr_t>(remote);

    if (!WriteRemote(hp, base, file.data(), nt->OptionalHeader.SizeOfHeaders)) {
        result.message = "header write failed"; CloseHandle(hp); return result;
    }

    auto* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (section->SizeOfRawData == 0) continue;
        size_t raw = section->SizeOfRawData;
        if (section->PointerToRawData + raw > file.size()) raw = file.size() - section->PointerToRawData;
        if (raw == 0) continue;
        if (!WriteRemote(hp, base + section->VirtualAddress, file.data() + section->PointerToRawData, raw)) {
            result.message = "section write failed"; CloseHandle(hp); return result;
        }
    }

    ApplyRelocations(hp, base, file, nt);
    if (!ResolveImports(hp, pid, base, file, nt, log)) {
        result.message = "import resolution failed"; CloseHandle(hp); return result;
    }
    ResolveDelayImports(hp, pid, base, file, nt);
    HookModuleFileName(hp, pid, base, file, nt, dllPath, log);

    uintptr_t entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    const uintptr_t startRva = FindExportRva(file, nt, "AetherStart");
    const uintptr_t start = startRva ? base + startRva : 0;

    // Boot path: the target was created suspended, so its entry point is staged
    // before the process runs a single instruction of its own. Nothing is
    // created, and anti-tamper is not yet decrypting, so the seam is open.
    if (suspendedThread) {
        std::string detail;
        if (!hostExe.empty() &&
            StageAtEntryPoint(hp, pid, hostExe, base, entry, start, detail)) {
            log("[map] " + detail);
            result.ok = true;
            result.base = base;
            result.message = detail;
            CloseHandle(hp);
            return result;
        }
        if (!detail.empty()) log("[map] entry staging failed: " + detail);

        // Fall back to repointing the suspended thread.
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(suspendedThread, &ctx)) {
            result.message = "GetThreadContext failed"; CloseHandle(hp); return result;
        }
        const uintptr_t resumeRip = static_cast<uintptr_t>(ctx.Rip);
        if (!resumeRip) { result.message = "thread has no instruction pointer"; CloseHandle(hp); return result; }

        {
            const std::string owner = ModuleContaining(hp, resumeRip);
            char where[160];
            sprintf_s(where, "resume rip 0x%llX in %s",
                      static_cast<unsigned long long>(resumeRip),
                      owner.empty() ? "<unmapped>" : owner.c_str());
            log(where);
        }

        std::vector<unsigned char> boot = BuildBootStub(base, entry, start, resumeRip);
        void* bootMem = VirtualAllocEx(hp, nullptr, boot.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!bootMem) { result.message = "boot stub allocation failed"; CloseHandle(hp); return result; }
        if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(bootMem), boot.data(), boot.size())) {
            result.message = "boot stub write failed"; CloseHandle(hp); return result;
        }

        ctx.Rip = reinterpret_cast<DWORD64>(bootMem);
        if (!SetThreadContext(suspendedThread, &ctx)) {
            result.message = "SetThreadContext failed"; CloseHandle(hp); return result;
        }

        result.ok = true;
        result.base = base;
        result.message = "boot patched; resume starts the module";
        CloseHandle(hp);
        return result;
    }

    // Path D: dispatch the boot on a worker the target's pool already owns. No
    // thread is created, so there is no foreign start address for anti-tamper to
    // reject - which is the only reason this route exists. The pool does not
    // exist at process creation, so the wait below is part of the path, not an
    // error: the client has to finish bringing its own loader up first.
    {
        const NtApi api = LoadNtApi();
        std::string detail;
        const ULONGLONG deadline = GetTickCount64() + 25000;
        for (;;) {
            if (RunViaThreadPool(api, hp, pid, base, entry, start, detail)) {
                log("[inject] " + detail);
                result.ok = true;
                result.base = base;
                result.message = detail;
                CloseHandle(hp);
                return result;
            }
            const bool notYet =
                detail.find("no worker factory") != std::string::npos ||
                detail.find("no completion port") != std::string::npos ||
                detail.find("no pool matched") != std::string::npos;
            if (!notYet || GetTickCount64() >= deadline) break;
            Sleep(100);
        }
        log("[inject] pool dispatch unavailable: " + detail);
    }

    RegisterExceptionTable(hp, pid, base, file, nt, log);
    RunTlsCallbacks(hp, base, file, nt, log);

    // Path C: boot the module on a thread the target's own pool creates. This
    // runs before Path A because it is the only shape Roblox's anti-tamper
    // accepts; on an ordinary target it is equally valid.
    {
        std::string detail;
        if (SpawnViaWorkerFactory(LoadNtApi(), hp, pid, base, entry, start, detail)) {
            log("[inject] " + detail);
            result.ok = true;
            result.base = base;
            result.message = detail;
            CloseHandle(hp);
            return result;
        }
        log("[inject] worker factory path unavailable: " + detail);
    }

    // Path A: a thread we create. Works on ordinary targets; Roblox's anti-tamper
    // terminates any thread whose start address is not inside a loaded module with
    // STATUS_INVALID_THREAD, so this is only a probe.
    std::vector<unsigned char> stub = BuildEntryStub(base, entry, 0);
    void* stubMem = VirtualAllocEx(hp, nullptr, stub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stubMem) { result.message = "stub allocation failed"; CloseHandle(hp); return result; }
    if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(stubMem), stub.data(), stub.size())) {
        result.message = "stub write failed"; CloseHandle(hp); return result;
    }

    bool attached = false;
    std::string probe;
    HANDLE thread = CreateRemoteThread(hp, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(stubMem), nullptr, 0, nullptr);
    if (!thread) {
        probe = "CreateRemoteThread failed (" + std::to_string(GetLastError()) + ")";
    } else {
        DWORD wait = WaitForSingleObject(thread, 8000);
        DWORD code = 0;
        GetExitCodeThread(thread, &code);
        CloseHandle(thread);
        if (wait == WAIT_OBJECT_0 && code == 1) {
            attached = true;
        } else {
            char buffer[96];
            sprintf_s(buffer, "thread rejected (exit 0x%08lX)", code);
            probe = buffer;
        }
    }

    result.base = base;
    result.ok = false;

    if (attached) {
        result.ok = true;
        result.message = "DllMain returned TRUE";
        if (startRva) {
            HANDLE worker = CreateRemoteThread(hp, nullptr, 0,
                                               reinterpret_cast<LPTHREAD_START_ROUTINE>(start),
                                               reinterpret_cast<LPVOID>(base), 0, nullptr);
            if (worker) {
                result.message += "; AetherStart spawned";
                CloseHandle(worker);
            } else {
                result.message += "; AetherStart spawn failed (" + std::to_string(GetLastError()) + ")";
            }
        }
        CloseHandle(hp);
        return result;
    }

    // Path B: ride a thread the target already owns. Opt-in only: on a target
    // with anti-tamper this repoint is fatal to the process, so it never runs as
    // a silent fallback after a failed injection.
    if (!allowHijack) {
        result.message = probe + "; no permitted thread-start path succeeded";
        CloseHandle(hp);
        return result;
    }

    std::vector<unsigned char> hijackStub = BuildEntryStub(base, entry, start);
    hijackStub.push_back(0xEB);  // jmp $
    hijackStub.push_back(0xFE);
    void* stubMemB = VirtualAllocEx(hp, nullptr, hijackStub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stubMemB) { result.message = "hijack stub allocation failed"; CloseHandle(hp); return result; }
    if (!WriteRemote(hp, reinterpret_cast<uintptr_t>(stubMemB), hijackStub.data(), hijackStub.size())) {
        result.message = "hijack stub write failed"; CloseHandle(hp); return result;
    }

    const size_t stackSize = 0x20000;
    void* stackBase = VirtualAllocEx(hp, nullptr, stackSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!stackBase) { result.message = "hijack stack allocation failed"; CloseHandle(hp); return result; }
    uintptr_t stackTop = (reinterpret_cast<uintptr_t>(stackBase) + stackSize) & ~static_cast<uintptr_t>(0xF);

    std::vector<DWORD> candidates;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID == pid) candidates.push_back(te.th32ThreadID);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }

    for (DWORD tid : candidates) {
        HANDLE target = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                                   THREAD_QUERY_INFORMATION, FALSE, tid);
        if (!target) continue;

        if (SuspendThread(target) == static_cast<DWORD>(-1)) { CloseHandle(target); continue; }

        CONTEXT saved{};
        saved.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(target, &saved)) { ResumeThread(target); CloseHandle(target); continue; }

        CONTEXT hijacked = saved;
        hijacked.Rip = reinterpret_cast<DWORD64>(stubMemB);
        hijacked.Rsp = stackTop - 8;   // entry alignment: RSP % 16 == 8 at the stub

        if (!SetThreadContext(target, &hijacked)) { ResumeThread(target); CloseHandle(target); continue; }
        ResumeThread(target);

        // Give the module time to reach the listener, then hand the thread back.
        Sleep(4000);
        SuspendThread(target);
        SetThreadContext(target, &saved);
        ResumeThread(target);
        CloseHandle(target);

        result.message = probe + "; hijacked tid " + std::to_string(tid);
        CloseHandle(hp);
        return result;
    }

    result.message = probe + "; no thread could be hijacked";
    CloseHandle(hp);
    return result;
}



InjectResult LoadModule(DWORD pid, const std::wstring& dllPath, const LogFn& log) {
    return LoadModuleEx(pid, dllPath, log, true);
}

InjectResult LoadModuleEx(DWORD pid, const std::wstring& dllPath, const LogFn& log, bool callStart) {
    InjectResult result{};
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        result.message = "module not found";
        return result;
    }

    std::string detail;
    uintptr_t base = 0;
    const bool ok = InjectFromDisk(pid, dllPath, base, detail, callStart);
    log("[map] " + detail);

    result.ok = ok;
    result.base = base;
    result.message = detail;
    return result;
}

