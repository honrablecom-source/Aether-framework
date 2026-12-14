#include "app.h"
#include "inject.h"
#include "executor.h"
#include <fstream>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <thread>

AppState g;
std::mutex g_mutex;
std::vector<std::pair<int, std::string>> g_logs;
std::string g_status = "idle";

void Log(int level, const std::string& line) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_logs.emplace_back(level, line);
    if (g_logs.size() > 2000) g_logs.erase(g_logs.begin(), g_logs.begin() + 1000);
}

void SetStatus(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_status = text;
}

std::string GetStatus() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_status;
}

std::string Narrow(const std::wstring& text) {
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Widen(const std::string& text) {
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::wstring ExeDir() {
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer);
    size_t split = path.find_last_of(L"\\/");
    return split == std::wstring::npos ? L"." : path.substr(0, split);
}

std::filesystem::path ScriptsDir() {
    return std::filesystem::path(ExeDir()) / L"scripts";
}

void LoadConfig() {
    std::ifstream in(std::filesystem::path(ExeDir()) / L"aether.ini");
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        if (key == "target") strncpy_s(g.target, value.c_str(), sizeof(g.target) - 1);
        else if (key == "dll") strncpy_s(g.dll, value.c_str(), sizeof(g.dll) - 1);
        else if (key == "port") g.port = atoi(value.c_str());
    }
    if (g.port < 1 || g.port > 65535) g.port = 6969;
}

void SaveConfig() {
    std::ofstream out(std::filesystem::path(ExeDir()) / L"aether.ini");
    if (!out) return;
    out << "target=" << g.target << "\n";
    out << "dll=" << g.dll << "\n";
    out << "port=" << g.port << "\n";
}

namespace {

std::wstring NewestClientExe() {
    const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
    if (!local) return {};
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::path(local) / L"Roblox" / L"Versions";
    if (!std::filesystem::exists(root, ec)) return {};

    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (!entry.is_directory()) continue;
        const auto exe = entry.path() / L"RobloxPlayerBeta.exe";
        if (!std::filesystem::exists(exe, ec)) continue;
        const auto stamp = std::filesystem::last_write_time(exe, ec);
        if (best.empty() || stamp > bestTime) { best = exe; bestTime = stamp; }
    }
    return best.wstring();
}

struct SpawnOutcome {
    InjectResult result{};
    DWORD pid = 0;
    std::wstring exe;
};

// Starts a fresh client and boots the module on one of the client's own pool
// workers. No thread is created in the target and no image section is written,
// because neither survives a stock client's anti-tamper: a foreign thread is
// terminated within a few seconds (measured: STATUS_THREAD_NOT_IN_PROCESS), and
// the host image is mapped read-only.
SpawnOutcome SpawnAndInject(const std::wstring& module, const LogFn& log) {
    SpawnOutcome out;
    out.exe = NewestClientExe();
    if (out.exe.empty()) {
        out.result.message = "no client under %LOCALAPPDATA%\\Roblox\\Versions";
        return out;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring command = L"\"" + out.exe + L"\"";
    if (!CreateProcessW(out.exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &si, &pi)) {
        out.result.message = "CreateProcess failed (" + std::to_string(GetLastError()) + ")";
        return out;
    }

    out.pid = pi.dwProcessId;
    log("client started, pid " + std::to_string(out.pid));

    out.result = LoadModule(out.pid, module, log);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return out;
}

} // namespace

void StartInject() {
    if (g.phase.load() == 1) { Log(2, "injection already running"); return; }

    const std::wstring module = Widen(g.dll);
    if (!std::filesystem::exists(module)) {
        Log(2, "module not found: " + Narrow(module));
        return;
    }

    g.phase = 1;
    SetStatus("injecting");
    Log(0, "module: " + Narrow(module));

    std::thread([module]() {
        DWORD pid = FindPid(Widen(g.target));
        InjectResult result{};

        if (pid == 0) {
            SpawnOutcome outcome = SpawnAndInject(module, [](const std::string& text) { Log(0, text); });
            result = outcome.result;
            if (!outcome.pid) g.phase = 0;
        } else {
            Log(0, "attaching to running pid " + std::to_string(pid));
            result = ManualMap(pid, module, [](const std::string& text) { Log(0, text); }, nullptr);
        }

        if (result.ok) {
            char base[64];
            sprintf_s(base, "0x%llX", static_cast<unsigned long long>(result.base));
            SetStatus(std::string("mapped at ") + base);
            g.phase = 2;
            Log(1, std::string("mapped at ") + base + " â€” " + result.message);
            g.moduleOnline = true;
        } else {
            SetStatus("inject failed");
            g.phase = 0;
            Log(2, "inject failed: " + result.message);
        }
    }).detach();
}

namespace {

volatile LONG g_headlessStop = 0;

BOOL WINAPI HeadlessCtrlHandler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_headlessStop, 1);
        return TRUE;
    }
    return FALSE;
}

void ConsoleLine(const std::string& text) {
    std::printf("%s\n", text.c_str());
    std::fflush(stdout);
}

// SUBSYSTEM:WINDOWS processes have no console when started from Explorer or by
// another GUI process, so the same lines go to disk as well.
void LogLine(const std::string& text) {
    ConsoleLine(text);
    static std::mutex lock;
    static std::filesystem::path path = [] {
        std::error_code ec;
        auto root = std::filesystem::path(std::filesystem::temp_directory_path(ec)) / L"Aether";
        std::filesystem::create_directories(root, ec);
        return root / L"headless.log";
    }();
    std::lock_guard<std::mutex> guard(lock);
    std::ofstream out(path, std::ios::app);
    if (out) out << text << "\n";
}

} // namespace

int RunHeadless(const std::wstring& mode, const std::wstring& dllPath, const std::wstring& targetExe,
                bool plainLoad) {
    const std::wstring module = dllPath.empty() ? (ExeDir() + L"\\AetherModule.dll") : dllPath;
    SetConsoleCtrlHandler(HeadlessCtrlHandler, TRUE);

    if (!std::filesystem::exists(module)) {
        LogLine("[!] module not found: " + Narrow(module));
        return 2;
    }
    LogLine("[.] module " + Narrow(module));

    const auto log = [](const std::string& text) { LogLine("[inject] " + text); };
    const bool watch = mode == L"watch";

    // --boot runs the loader stage against an arbitrary executable, which is how
    // the stage is validated on a disposable target before it is pointed at the
    // client.
    if (mode == L"boot") {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        std::wstring command = L"\"" + targetExe + L"\"";
        if (!CreateProcessW(targetExe.c_str(), command.data(), nullptr, nullptr, FALSE,
                            0, nullptr, nullptr, &si, &pi)) {
            LogLine("[!!] CreateProcess failed " + std::to_string(GetLastError()));
            return 1;
        }
        LogLine("[.] started pid " + std::to_string(pi.dwProcessId));
        InjectResult result = LoadModuleEx(pi.dwProcessId, module, log, !plainLoad);
        LogLine(std::string(result.ok ? "[ok] " : "[!!] ") + result.message);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return result.ok ? 0 : 1;
    }

    for (;;) {
        DWORD pid = FindPid(Widen(g.target));
        if (pid) {
            LogLine("[.] client already running, pid " + std::to_string(pid) +
                        " - boot injection only happens at process start");
            if (!watch) return 3;
        } else {
            SpawnOutcome outcome = SpawnAndInject(module, log);
            char code[8];
            sprintf_s(code, "%lu", static_cast<unsigned long>(outcome.pid));
            LogLine(std::string(outcome.result.ok ? "[ok] pid " : "[!!] pid ") + code +
                        ": " + outcome.result.message);
            if (!outcome.result.ok) {
                if (!watch) return 1;
                Sleep(2000);
                continue;
            }
            pid = outcome.pid;
        }

        if (!watch) return 0;

        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) {
            LogLine("[!!] cannot watch pid " + std::to_string(pid) + ", relaunching");
            Sleep(2000);
            continue;
        }
        while (!InterlockedCompareExchange(&g_headlessStop, 0, 0)) {
            if (WaitForSingleObject(process, 500) == WAIT_OBJECT_0) break;
        }
        if (InterlockedCompareExchange(&g_headlessStop, 0, 0)) {
            CloseHandle(process);
            LogLine("[.] stopped");
            return 0;
        }
        DWORD exit = 0;
        GetExitCodeProcess(process, &exit);
        CloseHandle(process);
        char exitCode[16];
        sprintf_s(exitCode, "0x%08lX", static_cast<unsigned long>(exit));
        LogLine(std::string("[.] client exited (") + exitCode + "), relaunching");
        Sleep(1500);
    }
}

void StartExecute() {    std::string lua(g.script);
    if (lua.empty()) { Log(2, "editor is empty"); return; }
    int port = g.port;
    Log(0, "executing " + std::to_string(lua.size()) + " bytes on port " + std::to_string(port));
    std::thread([lua, port]() {
        std::string error;
        if (ExecLua(static_cast<uint16_t>(port), lua, error)) Log(1, "script sent");
        else Log(2, "execute failed: " + error);
    }).detach();
}

void ProbeTimer() {
    if (g.probing.load()) return;
    g.probing = true;
    int port = g.port;
    std::thread([port]() {
        g.moduleOnline = ProbePort(static_cast<uint16_t>(port));
        g.probing = false;
    }).detach();
}


