#include "offsets.h"
#include "app.h"

#include <windows.h>
#include <tlhelp32.h>

#include <json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kClientName = "RobloxPlayerBeta.exe";
constexpr size_t kSignatureBytes = 24;

struct Section {
    uint32_t rva = 0;
    std::vector<uint8_t> data;
};

struct RemoteImage {
    uintptr_t base = 0;
    std::vector<Section> sections;

    bool Read(HANDLE proc, uintptr_t address, void* buffer, size_t size) const {
        SIZE_T got = 0;
        return ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(address), buffer, size, &got) && got == size;
    }
};

struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;   // 1 = compare, 0 = wildcard

    bool empty() const { return bytes.empty(); }
};

Pattern ParsePattern(const std::string& text) {
    Pattern pattern;
    std::istringstream stream(text);
    std::string token;
    while (stream >> token) {
        if (token == "?" || token == "??") {
            pattern.bytes.push_back(0);
            pattern.mask.push_back(0);
        } else {
            pattern.bytes.push_back(static_cast<uint8_t>(std::strtoul(token.c_str(), nullptr, 16)));
            pattern.mask.push_back(1);
        }
    }
    return pattern;
}

std::string FormatPattern(const uint8_t* data, size_t length) {
    std::string out;
    out.reserve(length * 3);
    char chunk[4];
    for (size_t i = 0; i < length; ++i) {
        std::snprintf(chunk, sizeof(chunk), "%02X", data[i]);
        if (i) out.push_back(' ');
        out += chunk;
    }
    return out;
}

std::vector<uint32_t> FindAll(const Section& section, const Pattern& pattern) {
    std::vector<uint32_t> hits;
    if (pattern.empty() || section.data.size() < pattern.bytes.size()) return hits;
    const size_t last = section.data.size() - pattern.bytes.size();
    const uint8_t first = pattern.bytes[0];
    const size_t length = pattern.bytes.size();

    size_t i = 0;
    while (i <= last) {
        const uint8_t* base = section.data.data();
        const void* found = pattern.mask[0]
            ? std::memchr(base + i, first, last - i + 1)
            : base + i;
        if (!found) break;
        const size_t at = static_cast<const uint8_t*>(found) - base;
        bool match = true;
        for (size_t j = 1; j < length; ++j) {
            if (pattern.mask[j] && base[at + j] != pattern.bytes[j]) { match = false; break; }
        }
        if (match) hits.push_back(section.rva + static_cast<uint32_t>(at));
        i = at + 1;
    }
    return hits;
}

const Section* SectionForRva(const RemoteImage& image, uint32_t rva) {
    for (const auto& section : image.sections) {
        if (rva >= section.rva && rva < section.rva + section.data.size()) return &section;
    }
    return nullptr;
}

bool ReadBytesAt(const RemoteImage& image, uint32_t rva, size_t length, std::vector<uint8_t>& out) {
    const Section* section = SectionForRva(image, rva);
    if (!section) return false;
    const size_t offset = rva - section->rva;
    if (offset + length > section->data.size()) return false;
    out.assign(section->data.begin() + offset, section->data.begin() + offset + length);
    return true;
}

DWORD FindClientPid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD pid = 0;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0) { pid = entry.th32ProcessID; break; }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return pid;
}

std::wstring ClientPathForPid(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t buffer[MAX_PATH]{};
    DWORD size = MAX_PATH;
    std::wstring path;
    if (QueryFullProcessImageNameW(proc, 0, buffer, &size)) path.assign(buffer, size);
    CloseHandle(proc);
    return path;
}

std::string FileVersion(const std::wstring& path) {
    if (path.empty()) return "unknown";
    DWORD handle = 0;
    DWORD bytes = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!bytes) return "unknown";
    std::vector<uint8_t> data(bytes);
    if (!GetFileVersionInfoW(path.c_str(), handle, bytes, data.data())) return "unknown";
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) return "unknown";
    char text[64];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u",
                  HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    return text;
}

bool OpenImage(DWORD pid, RemoteImage& image, std::string& error) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) { error = "module snapshot failed"; return false; }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    uintptr_t base = 0;
    DWORD imageSize = 0;
    if (Module32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, L"RobloxPlayerBeta.exe") == 0) {
                base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                imageSize = entry.modBaseSize;
                break;
            }
        } while (Module32NextW(snap, &entry));
    }
    CloseHandle(snap);
    if (!base) { error = "client module not found"; return false; }
    (void)imageSize;

    HANDLE proc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!proc) { error = "OpenProcess failed"; return false; }

    IMAGE_DOS_HEADER dos{};
    bool ok = ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base), &dos, sizeof(dos), nullptr);
    if (!ok || dos.e_magic != IMAGE_DOS_SIGNATURE) { CloseHandle(proc); error = "bad DOS header"; return false; }

    IMAGE_NT_HEADERS64 nt{};
    ok = ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + dos.e_lfanew), &nt, sizeof(nt), nullptr);
    if (!ok || nt.Signature != IMAGE_NT_SIGNATURE) { CloseHandle(proc); error = "bad NT header"; return false; }

    image.base = base;
    auto* section = IMAGE_FIRST_SECTION(&nt);
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i, ++section) {
        char name[9]{};
        std::memcpy(name, section->Name, 8);
        const bool wanted = std::strcmp(name, ".text") == 0 || std::strcmp(name, ".rdata") == 0;
        if (!wanted) continue;
        const uint32_t size = section->Misc.VirtualSize ? section->Misc.VirtualSize : section->SizeOfRawData;
        if (!size) continue;
        Section chunk;
        chunk.rva = section->VirtualAddress;
        chunk.data.resize(size);
        SIZE_T got = 0;
        if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + section->VirtualAddress),
                               chunk.data.data(), size, &got) || got == 0) {
            continue;
        }
        chunk.data.resize(got);
        image.sections.push_back(std::move(chunk));
    }
    CloseHandle(proc);
    if (image.sections.empty()) { error = "no readable sections"; return false; }
    return true;
}

std::string NowStamp() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d",
                  time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    return buffer;
}

std::string Hex(uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%X", value);
    return buffer;
}

OffsetSet g_cache;

} // namespace

std::wstring OffsetsPath() { return ExeDir() + L"\\offsets.json"; }
std::wstring SeedPath() { return ExeDir() + L"\\offsets.seed"; }

bool LoadOffsets(OffsetSet& out, std::string& error) {
    std::ifstream in(OffsetsPath());
    if (!in) { error = "offsets.json not found"; return false; }
    try {
        nlohmann::json root;
        in >> root;
        out = OffsetSet{};
        out.clientVersion = root.value("clientVersion", "unknown");
        out.clientPath = root.value("clientPath", "");
        out.scannedAt = root.value("scannedAt", "");
        for (const auto& item : root["offsets"]) {
            OffsetEntry entry;
            entry.name = item.value("name", "");
            entry.rva = item.value("rva", 0u);
            entry.signature = item.value("signature", "");
            entry.state = item.value("state", "unverified");
            if (!entry.name.empty()) out.entries.push_back(std::move(entry));
        }
        return true;
    } catch (const std::exception& ex) {
        error = std::string("offsets.json parse failed: ") + ex.what();
        return false;
    }
}

bool SaveOffsets(const OffsetSet& set, std::string& error) {
    nlohmann::json root;
    root["clientVersion"] = set.clientVersion;
    root["clientPath"] = set.clientPath;
    root["scannedAt"] = set.scannedAt;
    root["offsets"] = nlohmann::json::array();
    for (const auto& entry : set.entries) {
        nlohmann::json item;
        item["name"] = entry.name;
        item["rva"] = entry.rva;
        item["signature"] = entry.signature;
        item["state"] = entry.state;
        root["offsets"].push_back(std::move(item));
    }
    std::ofstream out(OffsetsPath(), std::ios::trunc);
    if (!out) { error = "cannot write offsets.json"; return false; }
    const std::string body = root.dump(2);
    out << body << std::endl;
    out.close();

    // The module reads the same file from %LOCALAPPDATA%\Aether so the in-process
    // side picks up a scan without the UI having to inject anything new.
    wchar_t root_dir[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", root_dir, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const std::wstring dir = std::wstring(root_dir) + L"\\Aether";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::ofstream mirror(dir + L"\\offsets.json", std::ios::trunc);
        if (mirror) mirror << body << std::endl;
    }

    return true;
}

bool SeedOffsetsFromTable(std::string& error) {
    std::ifstream in(SeedPath());
    if (!in) { error = "offsets.seed not found"; return false; }

    OffsetSet set;
    set.clientVersion = "unknown";
    set.scannedAt = NowStamp();
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        OffsetEntry entry;
        entry.name = line.substr(0, eq);
        entry.rva = static_cast<uint32_t>(std::strtoul(line.c_str() + eq + 1, nullptr, 16));
        entry.state = "unverified";
        set.entries.push_back(std::move(entry));
    }
    if (set.entries.empty()) { error = "offsets.seed is empty"; return false; }
    g_cache = set;
    return SaveOffsets(set, error);
}

ScanReport ScanClientOffsets() {
    ScanReport report;

    OffsetSet set;
    std::string error;
    if (!LoadOffsets(set, error)) {
        if (!SeedOffsetsFromTable(error)) {
            report.message = error;
            return report;
        }
        if (!LoadOffsets(set, error)) { report.message = error; return report; }
    }

    const DWORD pid = FindClientPid();
    if (!pid) { report.message = "RobloxPlayerBeta.exe is not running"; return report; }

    RemoteImage image;
    if (!OpenImage(pid, image, error)) { report.message = error; return report; }

    const std::wstring clientPath = ClientPathForPid(pid);
    set.clientPath = Narrow(clientPath);
    set.clientVersion = FileVersion(clientPath);
    set.scannedAt = NowStamp();

    for (auto& entry : set.entries) {
        ++report.total;

        if (entry.signature.empty()) {
            std::vector<uint8_t> bytes;
            if (entry.rva && ReadBytesAt(image, entry.rva, kSignatureBytes, bytes)) {
                entry.signature = FormatPattern(bytes.data(), bytes.size());
                entry.state = "captured";
                ++report.captured;
            } else {
                entry.state = "missing";
                ++report.missing;
                report.missingNames.push_back(entry.name);
            }
            continue;
        }

        const Pattern pattern = ParsePattern(entry.signature);
        std::vector<uint32_t> hits;
        for (const auto& section : image.sections) {
            auto found = FindAll(section, pattern);
            hits.insert(hits.end(), found.begin(), found.end());
        }

        if (hits.size() == 1) {
            if (hits[0] != entry.rva) { entry.rva = hits[0]; entry.state = "updated"; ++report.updated; }
            else { entry.state = "resolved"; }
        } else if (hits.empty()) {
            entry.state = "missing";
            ++report.missing;
            report.missingNames.push_back(entry.name);
        } else {
            entry.state = "ambiguous";
            ++report.ambiguous;
            report.missingNames.push_back(entry.name);
        }
    }

    report.clientVersion = set.clientVersion;
    g_cache = set;

    std::string saveError;
    if (!SaveOffsets(set, saveError)) { report.message = saveError; return report; }

    report.ok = true;
    report.message = "client " + set.clientVersion + ": " + std::to_string(report.total) + " entries, " +
                     std::to_string(report.updated) + " updated, " + std::to_string(report.captured) + " captured, " +
                     std::to_string(report.missing) + " missing, " + std::to_string(report.ambiguous) + " ambiguous";
    return report;
}

const OffsetSet& CurrentOffsets() { return g_cache; }

void RefreshOffsetsCache() {
    OffsetSet set;
    std::string error;
    if (LoadOffsets(set, error)) g_cache = std::move(set);
}

