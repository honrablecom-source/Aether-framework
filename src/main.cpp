#include "app.h"
#include "offsets.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <tchar.h>
#include <cstdio>
#include <shellapi.h>

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapChain = nullptr;
static ID3D11RenderTargetView* g_targetView = nullptr;

static void CreateRenderTarget() {
    ID3D11Texture2D* backBuffer = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (backBuffer) {
        g_device->CreateRenderTargetView(backBuffer, nullptr, &g_targetView);
        backBuffer->Release();
    }
}

static void CleanupRenderTarget() {
    if (g_targetView) { g_targetView->Release(); g_targetView = nullptr; }
}

static bool CreateDeviceD3D(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT flags = 0;
    D3D_FEATURE_LEVEL level;
    const D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                               levels, 2, D3D11_SDK_VERSION, &desc, &g_swapChain,
                                               &g_device, &level, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                                           levels, 2, D3D11_SDK_VERSION, &desc, &g_swapChain,
                                           &g_device, &level, &g_context);
    }
    if (hr != S_OK) return false;
    CreateRenderTarget();
    return true;
}

static void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;
    switch (msg) {
    case WM_SIZE:
        if (g_device && wParam != SIZE_MINIMIZED) {
            CleanupRenderTarget();
            g_swapChain->ResizeBuffers(0, LOWORD(lParam), HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
            CreateRenderTarget();
        }
        return 0;
    case WM_NCHITTEST: {
        // Borderless window: hand the eight resize zones back to DefWindowProc and
        // leave the rest to the client so the custom header can own dragging.
        POINT p{ static_cast<LONG>(static_cast<short>(LOWORD(lParam))),
                 static_cast<LONG>(static_cast<short>(HIWORD(lParam))) };
        ScreenToClient(hwnd, &p);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const LONG edge = 6;
        const bool left = p.x < edge;
        const bool right = p.x >= rc.right - edge;
        const bool top = p.y < edge;
        const bool bottom = p.y >= rc.bottom - edge;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        return HTCLIENT;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    // Headless driver. The window is only for interactively editing scripts; the
    // spawn-and-inject path has to be scriptable because it must run at the
    // moment the client is created.
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        std::wstring mode;
        std::wstring dllOverride;
        std::wstring targetExe;
        bool plainLoad = false;
        for (int i = 1; argv && i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--spawn") mode = L"spawn";
            else if (arg == L"--watch") mode = L"watch";
            else if (arg == L"--boot") mode = L"boot";
            else if (arg == L"--plain") plainLoad = true;
            else if (arg == L"--dll" && i + 1 < argc) dllOverride = argv[++i];
            else if (arg == L"--exe" && i + 1 < argc) targetExe = argv[++i];
        }
        if (argv) LocalFree(argv);

        if (!mode.empty()) {
            // SUBSYSTEM:WINDOWS has no console of its own; borrow the parent's so
            // the log is visible from a shell, and fall back to a new window.
            if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
            FILE* dummy = nullptr;
            freopen_s(&dummy, "CONOUT$", "w", stdout);
            freopen_s(&dummy, "CONOUT$", "w", stderr);

            g.dll[0] = 0;
            LoadConfig();
            const int code = RunHeadless(mode, dllOverride, targetExe, plainLoad);
            std::printf("\n[.] exit %d\n", code);
            std::fflush(stdout);
            if (dummy) std::fclose(dummy);
            FreeConsole();
            return code;
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"AetherWindow";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Aether", WS_POPUP,
                              120, 80, 1180, 740, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;

    // Rounded top-level corners to match the card geometry inside.
    {
        enum { DWMWA_WINDOW_CORNER_PREFERENCE_LOCAL = 33 };
        enum { DWMWCP_ROUND_LOCAL = 2 };
        const DWORD corners = DWMWCP_ROUND_LOCAL;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE_LOCAL, &corners, sizeof(corners));
    }
    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, instance);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    SetupStyle();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);

    std::string defaultDll = Narrow(ExeDir() + L"\\AetherModule.dll");
    if (g.dll[0] == 0 && defaultDll.size() < sizeof(g.dll))
        strcpy_s(g.dll, defaultDll.c_str());
    if (g.script[0] == 0)
        strcpy_s(g.script, "-- Aether\ntype Lua here, then press Execute or Ctrl+Enter\nprint(\"hello from Aether\")\n");
    LoadConfig();

    {
        OffsetSet probe;
        std::string offsetsError;
        if (!LoadOffsets(probe, offsetsError)) SeedOffsetsFromTable(offsetsError);
        RefreshOffsetsCache();
    }

    bool running = true;
    while (running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        double now = ImGui::GetTime();
        if (now - g.lastProbe > 2.0) {
            g.lastProbe = now;
            ProbeTimer();
        }
        DrawUI();

        ImGui::Render();
        const float clear[4] = { 0.03f, 0.03f, 0.045f, 1.0f };
        g_context->OMSetRenderTargets(1, &g_targetView, nullptr);
        g_context->ClearRenderTargetView(g_targetView, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swapChain->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, instance);
    return 0;
}



