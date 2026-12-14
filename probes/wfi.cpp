// Worker-factory injection harness: maps a module into a live process and boots
// it on a thread the target's own pool creates. Used to validate the technique
// against host.exe first, then against the anti-tamper-protected client.
#include "../src/inject.h"
#include <cstdio>
#include <cwchar>
#include <windows.h>

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        printf("usage: wfi.exe <pid|image.exe> <module.dll>\n");
        return 2;
    }

    DWORD pid = 0;
    if (argv[1][0] >= L'0' && argv[1][0] <= L'9') {
        pid = static_cast<DWORD>(wcstoul(argv[1], nullptr, 0));
    } else {
        pid = FindPid(argv[1]);
    }
    if (!pid) { printf("target not found: %ls\n", argv[1]); return 2; }

    printf("target pid=%lu module=%ls\n", static_cast<unsigned long>(pid), argv[2]);

    InjectResult result = ManualMap(pid, argv[2], [](const std::string& text) {
        printf("  [map] %s\n", text.c_str());
    });
    printf("ok=%d base=0x%llX message=%s\n", result.ok ? 1 : 0,
           static_cast<unsigned long long>(result.base), result.message.c_str());
    return result.ok ? 0 : 1;
}
