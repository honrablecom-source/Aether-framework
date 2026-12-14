#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <filesystem>

struct AppState {
    char target[260] = "RobloxPlayerBeta.exe";
    char dll[MAX_PATH] = "";
    int port = 6969;
    int tab = 0;
    std::atomic<int> phase{0};          // 0 idle, 1 injecting, 2 injected
    std::atomic<bool> moduleOnline{false};
    std::atomic<bool> probing{false};
    double lastProbe = 0.0;
    char script[1 << 20] = "";
};

extern AppState g;
extern std::mutex g_mutex;
extern std::vector<std::pair<int, std::string>> g_logs;
extern std::string g_status;

void Log(int level, const std::string& line);
void SetStatus(const std::string& text);
std::string GetStatus();

std::string Narrow(const std::wstring& text);
std::wstring Widen(const std::string& text);
std::wstring ExeDir();
std::filesystem::path ScriptsDir();

void LoadConfig();
void SaveConfig();
void StartInject();
void StartExecute();
void ProbeTimer();

// Headless driver: spawn-and-inject without the window, and keep the client
// alive by respawning it. Used by scripts and by the launcher shortcut.
int RunHeadless(const std::wstring& mode, const std::wstring& dllPath, const std::wstring& targetExe,
                bool plainLoad);

void SetupStyle();
void DrawUI();
