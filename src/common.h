#pragma once
// 动态壁纸工具（C++ 原生版）共享模块：路径 / 配置 / 播放器 HTML / Win32 工具
#include <windows.h>
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>

namespace fs = std::filesystem;

inline fs::path ExeDir() {
    wchar_t buf[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
}
inline fs::path WallpapersDir() { return ExeDir() / L"wallpapers"; }
inline fs::path ConfigPath() { return ExeDir() / L"config.json"; }
inline fs::path PreviewStatePath() { return ExeDir() / L"preview_state.json"; }
inline fs::path EnginePidPath() { return ExeDir() / L"wallpaper.pid"; }
inline fs::path PreviewPidPath() { return ExeDir() / L"preview.pid"; }
inline fs::path EnginePlayerPath() { return ExeDir() / L"_player.html"; }
inline fs::path PreviewPlayerPath() { return ExeDir() / L"_preview_player.html"; }
inline fs::path EngineWv2Dir() { return ExeDir() / L".wallpaper_engine_wv2"; }
inline fs::path PreviewWv2Dir() { return ExeDir() / L".wallpaper_preview_wv2"; }

inline const wchar_t* kEngineTitle = L"LiveWallpaper";
inline const wchar_t* kPreviewTitle = L"WallpaperPreview";
inline const wchar_t* kManagerTitle = L"动态壁纸";

// ---------------------------------------------------------------- 字符串
inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(),
                                nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n,
                        nullptr, nullptr);
    return s;
}
inline std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// ---------------------------------------------------------------- 文件
inline std::string ReadFileUtf8(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return "";
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
}
inline bool WriteFileUtf8(const fs::path& p, const std::string& data) {
    fs::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << data;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(p, ec); fs::rename(tmp, p, ec); }
    return !ec;
}

// ---------------------------------------------------------------- 极简 JSON
// 只解析本程序自己写的扁平配置：字符串/布尔字段，容错优先。
inline std::string JsonEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, 8, "\\u%04x", c); out += b; }
        else out += c;
    }
    return out;
}
inline bool JsonGetString(const std::string& json, const std::string& key,
                          std::string& value) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    pos = json.find('"', pos);
    if (pos == std::string::npos) return false;
    std::string out;
    for (size_t i = pos + 1; i < json.size(); ++i) {
        char c = json[i];
        if (c == '\\' && i + 1 < json.size()) {
            char e = json[++i];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'u' && i + 4 < json.size()) {
                unsigned code = (unsigned)strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16);
                i += 4;
                wchar_t wc = (wchar_t)code;
                out += WideToUtf8(std::wstring(1, wc));
            } else out += e;
        } else if (c == '"') {
            value = out;
            return true;
        } else out += c;
    }
    return false;
}
inline bool JsonGetBool(const std::string& json, const std::string& key,
                        bool& value) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    size_t t = json.find("true", pos), f = json.find("false", pos);
    if (t == std::string::npos && f == std::string::npos) return false;
    value = (t < f);
    return true;
}

struct Config {
    std::wstring wallpaper;   // 相对路径（正斜杠），空 = 未设置
    std::wstring fit = L"cover";
    bool autostart = true;
};
inline Config LoadConfig() {
    Config cfg;
    std::string json = ReadFileUtf8(ConfigPath());
    std::string s;
    if (JsonGetString(json, "wallpaper", s)) cfg.wallpaper = Utf8ToWide(s);
    if (JsonGetString(json, "fit", s)) cfg.fit = Utf8ToWide(s);
    JsonGetBool(json, "autostart", cfg.autostart);
    if (cfg.fit != L"cover" && cfg.fit != L"contain") cfg.fit = L"cover";
    return cfg;
}
inline void SaveConfig(const Config& cfg) {
    std::string json = "{\n  \"wallpaper\": \"" +
        JsonEscape(WideToUtf8(cfg.wallpaper)) + "\",\n  \"fit\": \"" +
        JsonEscape(WideToUtf8(cfg.fit)) + "\",\n  \"autostart\": " +
        (cfg.autostart ? "true" : "false") + ",\n  \"volume\": 0\n}\n";
    WriteFileUtf8(ConfigPath(), json);
}
inline fs::path ResolveWallpaper(const Config& cfg) {
    if (cfg.wallpaper.empty()) return {};
    fs::path p = ExeDir() / cfg.wallpaper;
    std::error_code ec;
    return fs::is_regular_file(p, ec) ? p : fs::path{};
}

// ---------------------------------------------------------------- 素材
enum class MediaKind { None, Html, Video, Image };
inline MediaKind KindOf(const fs::path& p) {
    std::wstring ext = ToLower(p.extension().wstring());
    if (ext == L".html" || ext == L".htm") return MediaKind::Html;
    if (ext == L".mp4" || ext == L".webm" || ext == L".mkv" ||
        ext == L".avi" || ext == L".mov" || ext == L".m4v")
        return MediaKind::Video;
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".png" ||
        ext == L".gif" || ext == L".webp" || ext == L".bmp")
        return MediaKind::Image;
    return MediaKind::None;
}
inline std::vector<fs::path> ListWallpapers() {
    std::error_code ec;
    fs::create_directories(WallpapersDir(), ec);
    std::vector<fs::path> out;
    for (auto& e : fs::directory_iterator(WallpapersDir(), ec)) {
        if (e.is_regular_file(ec) && KindOf(e.path()) != MediaKind::None)
            out.push_back(e.path());
    }
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) {
        return ToLower(a.filename().wstring()) < ToLower(b.filename().wstring());
    });
    return out;
}
inline fs::path UniqueDest(const std::wstring& name) {
    std::error_code ec;
    fs::create_directories(WallpapersDir(), ec);
    fs::path src(name);
    fs::path dest = WallpapersDir() / name;
    for (int i = 1; fs::exists(dest, ec); ++i) {
        dest = WallpapersDir() / (src.stem().wstring() + L"_" +
                                  std::to_wstring(i) + src.extension().wstring());
    }
    return dest;
}

// ---------------------------------------------------------------- 播放器 HTML
inline std::string FileUri(const fs::path& p) {
    std::string utf8 = WideToUtf8(fs::absolute(p).wstring());
    std::string out = "file:///";
    for (unsigned char c : utf8) {
        if (isalnum(c) || c == '/' || c == ':' || c == '.' || c == '-' ||
            c == '_' || c == '~') {
            out += (char)c;
        } else if (c == '\\') {
            out += '/';
        } else {
            char b[4];
            snprintf(b, 4, "%%%02X", c);
            out += b;
        }
    }
    return out;
}
inline std::string BuildPlayerHtml(const fs::path& media, const std::wstring& fitIn) {
    std::string fit = (fitIn == L"contain") ? "contain" : "cover";
    std::string body, extra, script;
    if (media.empty()) {
        body = "<div class=\"empty\"></div>";
        extra = ".empty{position:fixed;inset:0;"
                "background:linear-gradient(135deg,#eef2f7,#dde6f2)}";
    } else {
        std::string uri = FileUri(media);
        switch (KindOf(media)) {
        case MediaKind::Video:
            body = "<video class=\"media\" src=\"" + uri +
                   "\" autoplay loop muted playsinline></video>";
            script = "<script>const v=document.querySelector('video');"
                     "const keep=()=>{if(v.paused){v.play().catch(()=>{})}};"
                     "v.addEventListener('canplay',keep);"
                     "setInterval(keep,1000);keep();</script>";
            break;
        case MediaKind::Image:
            body = "<img class=\"media\" src=\"" + uri + "\" draggable=\"false\">";
            break;
        default:
            body = "<iframe class=\"media\" src=\"" + uri + "\"></iframe>";
            break;
        }
    }
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
           "<style>html,body{margin:0;padding:0;width:100%;height:100%;"
           "overflow:hidden;background:#101418}"
           ".media{position:fixed;inset:0;width:100%;height:100%;object-fit:" +
           fit + ";display:block;border:0}" + extra +
           "</style></head><body>" + body + script + "</body></html>";
}

// ---------------------------------------------------------------- PID / 进程
inline void WritePid(const fs::path& p) {
    WriteFileUtf8(p, std::to_string(GetCurrentProcessId()));
}
inline DWORD ReadPid(const fs::path& p) {
    std::string s = ReadFileUtf8(p);
    return s.empty() ? 0 : (DWORD)strtoul(s.c_str(), nullptr, 10);
}
inline bool PidAlive(DWORD pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}
inline bool KillPid(DWORD pid) {
    if (!pid || pid == GetCurrentProcessId()) return false;  // 防误杀自身
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!h) return false;
    bool ok = TerminateProcess(h, 0) != FALSE;
    CloseHandle(h);
    return ok;
}
inline void ClaimSingleInstance(const fs::path& pidPath) {
    DWORD old = ReadPid(pidPath);
    if (old && old != GetCurrentProcessId() && PidAlive(old)) {
        KillPid(old);
        for (int i = 0; i < 20 && PidAlive(old); ++i) Sleep(100);
    }
    WritePid(pidPath);
}
inline bool SpawnSelf(const std::wstring& args) {
    wchar_t exe[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    BOOL ok = CreateProcessW(exe, buf.data(), nullptr, nullptr, FALSE, 0,
                             nullptr, ExeDir().c_str(), &si, &pi);
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return ok != FALSE;
}

// ---------------------------------------------------------------- Win32 工具
inline void SetDpiAwareness() {
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
    if (SetProcessDpiAwarenessContext((DPI_AWARENESS_CONTEXT)-4)) return;
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        using Fn = HRESULT(WINAPI*)(int);
        auto fn = (Fn)GetProcAddress(shcore, "SetProcessDpiAwareness");
        if (fn && SUCCEEDED(fn(2))) return;
    }
    SetProcessDPIAware();
}
inline RECT VirtualScreen() {
    RECT r;
    r.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r.right = r.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r.bottom = r.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return r;
}
inline HWND FindWorkerW() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return nullptr;
    DWORD_PTR result = 0;
    SendMessageTimeoutW(progman, 0x052C, 0, 0, SMTO_NORMAL, 1000, &result);
    HWND found = nullptr;
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        if (FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr)) {
            HWND workerw = FindWindowExW(nullptr, hwnd, L"WorkerW", nullptr);
            if (workerw) *(HWND*)lp = workerw;
        }
        return TRUE;
    }, (LPARAM)&found);
    return found ? found : progman;
}
inline bool EmbedIntoDesktop(HWND hwnd) {
    HWND workerw = FindWorkerW();
    if (!workerw) return false;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_CHILD | WS_VISIBLE;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    ex = (ex & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT |
         WS_EX_NOACTIVATE;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    SetParent(hwnd, workerw);
    RECT vs = VirtualScreen();
    // 子窗口坐标相对 WorkerW 客户区，WorkerW 本身铺满虚拟屏幕
    SetWindowPos(hwnd, nullptr, 0, 0, vs.right - vs.left, vs.bottom - vs.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    return true;
}
inline void SetRoundedRegion(HWND hwnd, int w, int h, int radius) {
    if (w <= 0 || h <= 0) return;
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, radius * 2, radius * 2);
    if (rgn) SetWindowRgn(hwnd, rgn, TRUE);  // 成功后系统接管 rgn
}
inline DWORD WindowPid(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}
