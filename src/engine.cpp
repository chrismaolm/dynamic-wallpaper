// 桌面壁纸引擎模式（--engine）：WebView2 渲染并嵌入 WorkerW，图标之下、鼠标穿透
// 热切换：定时监视 config.json，壁纸/适配方式变化时直接导航新播放器页，
// 不重启进程、不重建 WebView2 环境（旧版每次应用都杀进程冷启动，是卡顿主因）。
#include "common.h"
#include "webview_host.h"

namespace {
WebViewHost g_host;
HWND g_hwnd = nullptr;
const UINT_PTR kGuardianTimer = 1, kWatchTimer = 2;
std::string g_lastKey;

std::string ConfigKey(const Config& cfg) {
    return WideToUtf8(cfg.wallpaper) + "|" + WideToUtf8(cfg.fit);
}

void WatchConfig() {
    Config cfg = LoadConfig();
    std::string key = ConfigKey(cfg);
    if (key == g_lastKey) return;
    g_lastKey = key;
    fs::path media = ResolveWallpaper(cfg);
    if (media.empty()) {  // 壁纸被清除：退出引擎
        PostQuitMessage(0);
        return;
    }
    WriteFileUtf8(EnginePlayerPath(), BuildPlayerHtml(media, cfg.fit));
    std::wstring url = Utf8ToWide(FileUri(EnginePlayerPath())) +
                       L"?t=" + std::to_wstring(GetTickCount64());
    g_host.Navigate(url);
}

void GuardianTick() {
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    HWND workerw = FindWorkerW();
    if (GetParent(g_hwnd) != workerw) {
        EmbedIntoDesktop(g_hwnd);
        g_host.ResizeToClient();
        return;
    }
    RECT rc, vs = VirtualScreen();
    GetWindowRect(g_hwnd, &rc);
    if (rc.right - rc.left != vs.right - vs.left ||
        rc.bottom - rc.top != vs.bottom - vs.top) {
        SetWindowPos(g_hwnd, nullptr, 0, 0, vs.right - vs.left,
                     vs.bottom - vs.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_host.ResizeToClient();
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        g_host.ResizeToClient();
        return 0;
    case WM_TIMER:
        if (wp == kGuardianTimer) GuardianTick();
        else if (wp == kWatchTimer) WatchConfig();
        return 0;
    case WM_DESTROY:
        g_host.Close();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

int RunEngine() {
    ClaimSingleInstance(EnginePidPath());
    Config cfg = LoadConfig();
    fs::path media = ResolveWallpaper(cfg);
    if (media.empty()) return 0;  // 未设置壁纸：静默退出
    g_lastKey = ConfigKey(cfg);
    WriteFileUtf8(EnginePlayerPath(), BuildPlayerHtml(media, cfg.fit));

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LiveWallpaperClass";
    wc.hbrBackground = CreateSolidBrush(RGB(16, 20, 24));
    RegisterClassW(&wc);

    RECT vs = VirtualScreen();
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, kEngineTitle,
                             WS_POPUP, vs.left, vs.top,
                             vs.right - vs.left, vs.bottom - vs.top,
                             nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return 1;

    std::error_code ec;
    fs::create_directories(EngineWv2Dir(), ec);
    std::wstring url = Utf8ToWide(FileUri(EnginePlayerPath()));
    g_host.Init(g_hwnd, EngineWv2Dir().wstring(), 0xFF101418, [url]() {
        g_host.Navigate(url);
        // 首帧就绪后嵌入桌面层并显示，避免白闪/抢焦点
        EmbedIntoDesktop(g_hwnd);
        g_host.ResizeToClient();
        ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    });
    SetTimer(g_hwnd, kGuardianTimer, 2000, nullptr);
    SetTimer(g_hwnd, kWatchTimer, 400, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
