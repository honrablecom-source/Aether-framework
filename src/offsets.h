#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Auto offset getter/updater.
//
// Baseline offsets come from offsets.json next to Aether.exe, seeded from
// offsets.seed (generated out of the module's client_offsets.hpp). A scan
// captures a byte signature at each baseline RVA from the running client, then
// re-locates that signature after a client update. Entries whose signature no
// longer resolves uniquely are reported as missing or ambiguous instead of
// silently pointing at the wrong function.

struct OffsetEntry {
    std::string name;
    uint32_t rva = 0;
    std::string signature;
    std::string state;   // captured | updated | missing | ambiguous | unverified
};

struct OffsetSet {
    std::string clientVersion;
    std::string clientPath;
    std::string scannedAt;
    std::vector<OffsetEntry> entries;
};

struct ScanReport {
    bool ok = false;
    std::string message;
    std::string clientVersion;
    int total = 0;
    int captured = 0;
    int updated = 0;
    int missing = 0;
    int ambiguous = 0;
    std::vector<std::string> missingNames;
};

std::wstring OffsetsPath();
std::wstring SeedPath();

bool LoadOffsets(OffsetSet& out, std::string& error);
bool SaveOffsets(const OffsetSet& set, std::string& error);
bool SeedOffsetsFromTable(std::string& error);

ScanReport ScanClientOffsets();

const OffsetSet& CurrentOffsets();
void RefreshOffsetsCache();
