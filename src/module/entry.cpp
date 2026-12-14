#include <Utilitys/Utils.hpp>
#include <Utilitys/Globals.hpp>
#include <Utilitys/Log.hpp>
#include <Utilitys/Communication/Communication.hpp>
#include <RBX/task_scheduler/task_scheduler.hpp>
#include <Utilitys/TPHandler.hpp>
#include <Renderer/graphics.h>
#include <RBX/environment/libs/raknet/raknet.hpp>
#include <CrashHandler.hpp>

#include <filesystem>
#include <thread>
#include <atomic>
#include <windows.h>

void raknetwatcher() {
    while (true) {
        uintptr_t RakNet = 0;
        while (!(RakNet = task_scheduler::GetJobByTypeName("Net Peer Send"))) {
            Sleep(250);
        }

        Raknet::InitializeHook(RakNet);

        while (task_scheduler::GetJobByTypeName("Net Peer Send") != 0) {

        }

        Raknet::ResetHook();
    }
}


std::filesystem::path AetherRoot()
{
    char buffer[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableA("LOCALAPPDATA", buffer, MAX_PATH);
    if (length > 0 && length < MAX_PATH)
        return std::filesystem::path(buffer) / "Aether";
    return std::filesystem::path("C:\\Aether");
}

// Boot diagnostics: kernel32 only, so it works before the CRT is trusted.
static void TracePoint(const char* tag)
{
    char root[MAX_PATH]{};
    if (GetEnvironmentVariableA("LOCALAPPDATA", root, MAX_PATH) == 0)
        return;

    char dir[MAX_PATH]{};
    snprintf(dir, sizeof(dir), "%s\\Aether", root);
    CreateDirectoryA(dir, nullptr);

    char path[MAX_PATH]{};
    snprintf(path, sizeof(path), "%s\\Aether\\trace.log", root);

    HANDLE handle = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return;

    DWORD written = 0;
    WriteFile(handle, tag, static_cast<DWORD>(strlen(tag)), &written, nullptr);
    WriteFile(handle, "\r\n", 2, &written, nullptr);
    CloseHandle(handle);
}
void MainThread(HMODULE hModule)
{
    TracePoint("MainThread entered");

    const std::filesystem::path appRoot = AetherRoot();
    TracePoint("root resolved");

    Shared::workspace_folder = appRoot / "Workspace";
    Shared::autoexecute_folder = appRoot / "AutoExecute";
    Shared::scripts_folder = appRoot / "Scripts";
    Shared::scripts_executed_folder = appRoot / "Scripts" / "ScriptsExecuted";

    {
        std::error_code ec;
        std::filesystem::create_directories(Shared::workspace_folder, ec);
        std::filesystem::create_directories(Shared::autoexecute_folder, ec);
        std::filesystem::create_directories(Shared::scripts_folder, ec);
        std::filesystem::create_directories(Shared::scripts_executed_folder, ec);
    }
    TracePoint("folders created");

    TracePoint("before logfile message");
    LogFile::Message("Module", "aether attached");
    TracePoint("after logfile message");

    LOGF("Module", "Aether module attached; pid=%lu base=%p", GetCurrentProcessId(), hModule);
    TracePoint("first log written");

    Communication::Initialize();
    TracePoint("communication initialized");

    TpHandler::Initialize();
    TracePoint("teleport handler initialized");

    std::thread([]() {
        module::core::graphics::graphics->initialize();
    }).detach();
    TracePoint("graphics thread started");
}

extern "C" IMAGE_DOS_HEADER __ImageBase;

// The loader registers a module's .pdata when it maps an image. A manually mapped
// image has none, so the first C++ exception unwinds through an unregistered frame
// and takes the process down. Register it from inside the module instead of
// spawning a helper thread, which is the one shape anti-tamper always rejects.
static void RegisterModuleExceptionTable()
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(&__ImageBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        reinterpret_cast<const unsigned char*>(dos) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir.Size == 0)
        return;

    auto* table = reinterpret_cast<RUNTIME_FUNCTION*>(
        const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(dos) + dir.VirtualAddress));
    RtlAddFunctionTable(table, dir.Size / sizeof(RUNTIME_FUNCTION),
                        reinterpret_cast<DWORD64>(dos));
}

// A manually mapped image is absent from the loader list, so the module must be
// started from a thread the injector owns. Both paths funnel through this guard
// so the module initializes exactly once whether it arrives by LoadLibrary or map.
static std::atomic<bool> g_started{ false };

extern "C" __declspec(dllexport) DWORD WINAPI AetherStart(LPVOID param)
{
    TracePoint("AetherStart entered");
    if (g_started.exchange(true))
        return 0;

    TracePoint("AetherStart guard passed");

    RegisterModuleExceptionTable();
    TracePoint("exception table registered");

    // Installed here rather than in DllMain: the handler pulls CRT state that is
    // not valid while the loader lock is held during process attach.
    CrashHandler::Initialize();
    TracePoint("crash handler installed");

    MainThread(static_cast<HMODULE>(param));
    TracePoint("AetherStart returned");
    return 0;
}

// DllMain runs under the loader lock, on the entry thread the mapper creates.
// Spawning the worker from here runs CRT code before the CRT finishes its own
// attach inside this same call, and the second pass faults during unwind. The
// injector calls AetherStart after this returns.
BOOL APIENTRY DllMain(HMODULE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved)
{
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hModule);

    return TRUE;
}

