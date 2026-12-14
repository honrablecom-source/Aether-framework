// Reads a target's process mitigation policies through the Win32 wrapper, which
// handles the per-policy structure sizing. A signature (ACG) policy is what makes
// CreateRemoteThread return STATUS_INVALID_THREAD (0xC000071C) regardless of the
// start address, and it decides whether a pool-created thread at our code is
// rejected the same way.
#include <cstdio>
#include <windows.h>
#include <tlhelp32.h>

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

struct PolicyName { PROCESS_MITIGATION_POLICY policy; const char* name; };

static const PolicyName kPolicies[] = {
    { ProcessDEPPolicy,                 "DEP" },
    { ProcessASLRPolicy,                "ASLR" },
    { ProcessDynamicCodePolicy,         "DynamicCode" },
    { ProcessStrictHandleCheckPolicy,   "StrictHandle" },
    { ProcessSystemCallDisablePolicy,   "SystemCallDisable" },
    { ProcessExtensionPointDisablePolicy, "ExtensionPointDisable" },
    { ProcessControlFlowGuardPolicy,    "CFG" },
    { ProcessSignaturePolicy,           "Signature (ACG)" },
    { ProcessFontDisablePolicy,         "FontDisable" },
    { ProcessImageLoadPolicy,           "ImageLoad" },
    { ProcessSystemCallFilterPolicy,    "SystemCallFilter" },
    { ProcessPayloadRestrictionPolicy,  "PayloadRestriction" },
    { ProcessChildProcessPolicy,        "ChildProcess" },
    { ProcessSideChannelIsolationPolicy, "SideChannelIsolation" },
};

int wmain(int argc, wchar_t** argv) {
    const wchar_t* target = argc >= 2 ? argv[1] : L"RobloxPlayerBeta.exe";
    DWORD pid = 0;
    if (target[0] >= L'0' && target[0] <= L'9') pid = static_cast<DWORD>(wcstoul(target, nullptr, 0));
    else pid = FindPid(target);
    if (!pid) { printf("not running: %ls\n", target); return 2; }

    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) hp = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) { printf("open failed %lu\n", GetLastError()); return 3; }

    printf("pid=%lu\n", static_cast<unsigned long>(pid));
    for (const auto& entry : kPolicies) {
        unsigned char buffer[16]{};
        if (GetProcessMitigationPolicy(hp, entry.policy, buffer, sizeof(buffer))) {
            unsigned long long raw = 0;
            memcpy(&raw, buffer, sizeof(buffer) < 8 ? sizeof(buffer) : 8);
            printf("  %-22s 0x%016llX", entry.name, raw);
            if (entry.policy == ProcessSignaturePolicy) {
                auto* sig = reinterpret_cast<PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY*>(buffer);
                printf("  [microsoft_only=%u store_only=%u opt_in=%u]",
                       sig->MicrosoftSignedOnly, sig->StoreSignedOnly, sig->MitigationOptIn);
            }
            printf("\n");
        } else {
            printf("  %-22s unavailable (%lu)\n", entry.name, GetLastError());
        }
    }

    CloseHandle(hp);
    return 0;
}
