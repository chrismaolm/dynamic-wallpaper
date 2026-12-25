// 预览渲染模式（--preview）：WebView2 渲染选中壁纸，窗口由管理器跨进程嵌入预览区
#include "common.h"
#include "webview_host.h"

namespace {
WebViewHost g_host;
HWND g_hwnd = nullptr;
std::string g_lastKey;
bool g_wasVisible = true;
const UINT_PTR kWatchTimer = 1;

struct Target { fs::path media; std::wstring fit = L"cover"; };
Target CurrentTarget() {
    Target t;
    std::string json = ReadFileUtf8(PreviewStatePath());
    std::string s;
    if (JsonGetString(json, "path", s) && !s.empty()) {
        fs::path p = ExeDir() / Utf8ToWide(s);
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) t.media = p;
    }
    if (JsonGetString(json, "fit", s)) t.fit = Utf8ToWide(s);
    return t;
}

void Reload(bool force) {
    Target t = CurrentTarget();
    std::string key = WideToUtf8(t.media.wstring()) + "|" + WideToUtf8(t.fit);
    if (!force && key == g_lastKey) return;
    g_lastKey = key;
    WriteFileUtf8(PreviewPlayerPath(), BuildPlayerHtml(t.media, t.fit));
    std::wstring url = Utf8ToWide(FileUri(PreviewPlayerPath())) +
                       L"?t=" + std::to_wstring(GetTickCount64());
    g_host.Navigate(url);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        g_host.ResizeToClient();
        return 0;
    case WM_TIMER:
        if (wp == kWatchTimer) {
            Reload(false);
            // 管理器最小化到托盘/隐藏时暂停预览渲染，避免与桌面引擎双份跑同一 HTML
            bool vis = IsWindowVisible(hwnd) != FALSE;
            if (vis != g_wasVisible) {
                g_wasVisible = vis;
                g_host.SetVisible(vis);
                if (vis) g_host.ResizeToClient();
            }
        }
        return 0;
    case WM_DESTROY:
        g_host.Close();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace

int RunPreview() {
    ClaimSingleInstance(PreviewPidPath());
    Target t = CurrentTarget();
    WriteFileUtf8(PreviewPlayerPath(), BuildPlayerHtml(t.media, t.fit));
    g_lastKey = WideToUtf8(t.media.wstring()) + "|" + WideToUtf8(t.fit);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WallpaperPreviewClass";
    wc.hbrBackground = CreateSolidBrush(RGB(233, 238, 245));
    RegisterClassW(&wc);

    // 初始隐藏，管理器嵌入预览区后负责显示与尺寸
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, kPreviewTitle,
                             WS_POPUP, 0, 0, 640, 400,
                             nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return 1;

    std::error_code ec;
    fs::create_directories(PreviewWv2Dir(), ec);
    std::wstring url = Utf8ToWide(FileUri(PreviewPlayerPath()));
    g_host.Init(g_hwnd, PreviewWv2Dir().wstring(), 0xFFE9EEF5, [url]() {
        g_host.Navigate(url);
    });
    SetTimer(g_hwnd, kWatchTimer, 300, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
