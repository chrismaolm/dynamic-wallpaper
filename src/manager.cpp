// 管理器模式：Win32 + GDI+ 自绘界面（白圆角面板/线稿图标/浮层动画/托盘）
#define NOMINMAX
#include "common.h"
#include <objidl.h>
#include <gdiplus.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <map>
#include <cmath>
#include <thread>

using namespace Gdiplus;

namespace {

// 配色（ARGB）— 2026-12-21 按新设计图：白卡片/浅灰蓝边框/浅蓝选中/类型色图标底
const Color C_BORDER(255, 219, 227, 238);
const Color C_PANEL(255, 255, 255, 255);
const Color C_SIDEBAR(255, 255, 255, 255);
const Color C_DIVIDER(255, 232, 237, 244);
const Color C_TEXT(255, 26, 34, 48);
const Color C_SUB(255, 138, 149, 166);
const Color C_ACCENT(255, 16, 185, 129);
const Color C_ACCENT_DARK(255, 5, 150, 105);
const Color C_BLUE(255, 37, 99, 235);
const Color C_DANGER(255, 239, 68, 68);
const Color C_SELECT(255, 234, 241, 254);
const Color C_HOVER(255, 243, 246, 251);
const Color C_PREVIEW_BG(255, 13, 36, 34);
// 类型图标底色：视频浅灰 / HTML 浅蓝 / 图片浅绿
const Color C_CHIP_VIDEO(255, 241, 244, 248);
const Color C_CHIP_HTML(255, 234, 241, 254);
const Color C_CHIP_IMAGE(255, 231, 248, 238);
const Color C_ICON_VIDEO(255, 71, 85, 105);
const Color C_ICON_IMAGE(255, 22, 163, 74);

Color LerpColor(Color a, Color b, double t) {
    auto mix = [t](int x, int y) { return (BYTE)std::lround(x + (y - x) * t); };
    return Color(mix(a.GetA(), b.GetA()), mix(a.GetR(), b.GetR()),
                 mix(a.GetG(), b.GetG()), mix(a.GetB(), b.GetB()));
}

void RoundRectPath(GraphicsPath& path, RectF r, float radius) {
    float d = radius * 2;
    path.Reset();
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}
void FillRoundRect(Graphics& g, RectF r, float radius, const Brush& brush) {
    GraphicsPath path;
    RoundRectPath(path, r, radius);
    g.FillPath(&brush, &path);
}
void StrokeRoundRect(Graphics& g, RectF r, float radius, const Pen& pen) {
    GraphicsPath path;
    RoundRectPath(path, r, radius);
    g.DrawPath(&pen, &path);
}

const UINT WM_TRAYICON = WM_USER + 1;
const UINT WM_LOCKSCREEN_DONE = WM_USER + 2;
const UINT_PTR TIMER_ANIM = 1, TIMER_POLL = 2, TIMER_EMBED = 3,
               TIMER_FOLDER = 4, TIMER_PREVIEW = 5;
const int CMD_SHOW = 1001, CMD_EXIT = 1002, CMD_FIT_COVER = 2001,
          CMD_FIT_CONTAIN = 2002, CMD_LOCKSCREEN = 2003;

struct Manager {
    HWND hwnd = nullptr, overlay = nullptr, previewHost = nullptr;
    Config cfg;
    std::vector<fs::path> files;
    int selected = -1, hoverIdx = -1, scroll = 0;
    std::map<int, double> glow;
    double scale = 1.0;
    // 布局矩形（客户区像素）
    RECT rcTitle{}, rcMin{}, rcClose{}, rcSidebar{}, rcList{}, rcAdd{},
         rcDel{}, rcPreview{};
    // 悬停状态
    bool minHover = false, closeHover = false, addHover = false,
         delHover = false, btnHover = false, menuHover = false;
    // 浮层动画状态
    double btnScale = 1.0, tip = 0.0;
    double ripple = -1, pulse = -1;          // -1 = 未播放
    ULONGLONG applyStart = 0, bubbleUntil = 0, exemptUntil = 0;
    std::wstring bubbleText = L"壁纸正在加载…";
    bool bubbleShown = false;
    bool loading = false;
    ULONGLONG loadingUntil = 0;
    double spin = 0;
    fs::path pendingPreview;  // 防抖：快速切换时只加载最后选中的一张
    // 窗口/进程状态
    bool modalOpen = false, overlayVisible = false, trayVisible = false;
    HWND previewHwnd = nullptr;
    DWORD previewPid = 0;  // 缓存，避免焦点轮询每 200ms 读一次 pid 文件
    SIZE previewSize{0, 0};
    NOTIFYICONDATAW trayData{};
    HICON trayIcon = nullptr;

    int S(double v) const { return (int)std::lround(v * scale); }
    fs::path CurrentPath() const { return ResolveWallpaper(cfg); }
};

Manager g;

void Layout() {
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    int border = g.S(2), titleH = g.S(54);
    g.rcTitle = {border, border, W - border, border + titleH};
    int btnW = g.S(46);
    g.rcClose = {W - g.S(14) - btnW, border + g.S(6), W - g.S(14),
                 border + titleH - g.S(6)};
    g.rcMin = {g.rcClose.left - btnW, border + g.S(6), g.rcClose.left,
               border + titleH - g.S(6)};
    int bodyTop = border + titleH + g.S(4);
    int bodyBottom = H - g.S(18);
    int sideX = g.S(18), sideW = g.S(258);
    g.rcSidebar = {sideX, bodyTop, sideX + sideW, bodyBottom};
    g.rcList = {sideX + g.S(2), bodyTop + g.S(2), sideX + sideW - g.S(12),
                bodyBottom - g.S(56)};
    g.rcAdd = {sideX + g.S(6), bodyBottom - g.S(48),
               sideX + g.S(46), bodyBottom - g.S(8)};
    g.rcDel = {sideX + g.S(50), bodyBottom - g.S(48),
               sideX + g.S(90), bodyBottom - g.S(8)};
    g.rcPreview = {sideX + sideW + g.S(18), bodyTop, W - g.S(18), bodyBottom};
    if (g.previewHost) {
        MoveWindow(g.previewHost, g.rcPreview.left, g.rcPreview.top,
                   g.rcPreview.right - g.rcPreview.left,
                   g.rcPreview.bottom - g.rcPreview.top, TRUE);
        SetRoundedRegion(g.previewHost,
                         g.rcPreview.right - g.rcPreview.left,
                         g.rcPreview.bottom - g.rcPreview.top, g.S(18));
    }
}

std::wstring Truncate(Graphics& gdi, const std::wstring& text, Font& font,
                      float maxPx) {
    // 缓存截断结果：旧版每次重绘对每个列表项逐字 MeasureString，hover 动画时很贵
    static std::map<std::wstring, std::wstring> cache;
    static float cacheWidth = -1;
    if (cacheWidth != maxPx) { cache.clear(); cacheWidth = maxPx; }
    auto it = cache.find(text);
    if (it != cache.end()) return it->second;
    RectF box;
    gdi.MeasureString(text.c_str(), -1, &font, PointF(0, 0), &box);
    std::wstring result;
    if (box.Width <= maxPx) {
        result = text;
    } else {
        std::wstring s = text;
        result = L"…";
        while (!s.empty()) {
            s.pop_back();
            std::wstring cand = s + L"…";
            gdi.MeasureString(cand.c_str(), -1, &font, PointF(0, 0), &box);
            if (box.Width <= maxPx) { result = cand; break; }
        }
    }
    if (cache.size() > 512) cache.clear();
    cache[text] = result;
    return result;
}

void DrawTypeIcon(Graphics& gdi, float cx, float cy, MediaKind kind) {
    float s = (float)g.scale;
    // 浅色圆角方形图标底（按类型分色）
    Color chip = kind == MediaKind::Video ? C_CHIP_VIDEO
                 : kind == MediaKind::Image ? C_CHIP_IMAGE
                                            : C_CHIP_HTML;
    SolidBrush chipBrush(chip);
    FillRoundRect(gdi, RectF(cx - 15 * s, cy - 15 * s, 30 * s, 30 * s),
                  9 * s, chipBrush);
    if (kind == MediaKind::Video) {
        Pen pen(C_ICON_VIDEO, 1.6f * s);
        StrokeRoundRect(gdi, RectF(cx - 8 * s, cy - 6.5f * s, 16 * s, 13 * s),
                        3.5f * s, pen);
        PointF tri[3] = {{cx - 2.5f * s, cy - 3.5f * s},
                         {cx - 2.5f * s, cy + 3.5f * s}, {cx + 3.5f * s, cy}};
        SolidBrush brush(C_ICON_VIDEO);
        gdi.FillPolygon(&brush, tri, 3);
    } else if (kind == MediaKind::Image) {
        Pen pen(C_ICON_IMAGE, 1.6f * s);
        pen.SetLineJoin(LineJoinRound);
        StrokeRoundRect(gdi, RectF(cx - 8 * s, cy - 6.5f * s, 16 * s, 13 * s),
                        3.5f * s, pen);
        gdi.DrawEllipse(&pen, cx - 5 * s, cy - 4.5f * s, 4 * s, 4 * s);
        PointF pts[5] = {{cx - 6.5f * s, cy + 5 * s}, {cx - 1.5f * s, cy + 0.5f * s},
                         {cx + 1.5f * s, cy + 3 * s}, {cx + 4 * s, cy + 0.5f * s},
                         {cx + 6.5f * s, cy + 5 * s}};
        gdi.DrawLines(&pen, pts, 5);
    } else {
        Font font(L"Microsoft YaHei UI", 10 * s, FontStyleBold, UnitPixel);
        SolidBrush brush(C_BLUE);
        StringFormat fmt;
        fmt.SetAlignment(StringAlignmentCenter);
        fmt.SetLineAlignment(StringAlignmentCenter);
        gdi.DrawString(L"</>", -1, &font, RectF(cx - 15 * s, cy - 10 * s,
                                                30 * s, 20 * s), &fmt, &brush);
    }
}

void PaintMain(HDC hdc) {
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    {
        Graphics gdi(mem);
        gdi.SetSmoothingMode(SmoothingModeAntiAlias);
        gdi.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        float s = (float)g.scale;
        SolidBrush borderBrush(C_BORDER), panelBrush(C_PANEL),
            sideBrush(C_SIDEBAR), textBrush(C_TEXT), subBrush(C_SUB);
        gdi.FillRectangle(&borderBrush, 0, 0, W, H);
        FillRoundRect(gdi, RectF((float)g.S(1), (float)g.S(1),
                                 (float)(W - g.S(2)), (float)(H - g.S(2))),
                      18 * s, panelBrush);

        Font fontTitle(L"Microsoft YaHei UI", 17 * s, FontStyleBold, UnitPixel);
        Font fontSub(L"Microsoft YaHei UI", 12.5f * s, FontStyleRegular, UnitPixel);
        Font fontList(L"Microsoft YaHei UI", 14 * s, FontStyleRegular,
                      UnitPixel);
        Font fontListSel(L"Microsoft YaHei UI", 14 * s, FontStyleBold,
                         UnitPixel);
        StringFormat leftFmt;
        leftFmt.SetLineAlignment(StringAlignmentCenter);
        gdi.DrawString(L"动态壁纸", -1, &fontTitle,
                       RectF((float)g.S(26), (float)g.rcTitle.top,
                             130 * s, (float)(g.rcTitle.bottom - g.rcTitle.top)),
                       &leftFmt, &textBrush);
        gdi.DrawString(L"点选预览 · 绿色对勾设为壁纸", -1, &fontSub,
                       RectF((float)g.S(112), (float)g.rcTitle.top,
                             280 * s, (float)(g.rcTitle.bottom - g.rcTitle.top)),
                       &leftFmt, &subBrush);

        // ─ / ✕ 线框按钮
        auto titleBtn = [&](RECT r, bool hover, bool isClose) {
            if (hover) {
                SolidBrush hb(isClose ? C_DANGER : Color(255, 241, 245, 249));
                FillRoundRect(gdi,
                              RectF((float)r.left, (float)r.top,
                                    (float)(r.right - r.left),
                                    (float)(r.bottom - r.top)),
                              10 * s, hb);
            }
            Color c = (hover && isClose) ? Color(255, 255, 255, 255)
                                         : Color(255, 100, 116, 139);
            Pen pen(c, 1.6f * s);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            float cx = (r.left + r.right) / 2.0f;
            float cy = (r.top + r.bottom) / 2.0f;
            if (isClose) {
                float d = 5.5f * s;
                gdi.DrawLine(&pen, cx - d, cy - d, cx + d, cy + d);
                gdi.DrawLine(&pen, cx + d, cy - d, cx - d, cy + d);
            } else {
                gdi.DrawLine(&pen, cx - 6.5f * s, cy, cx + 6.5f * s, cy);
            }
        };
        titleBtn(g.rcMin, g.minHover, false);
        titleBtn(g.rcClose, g.closeHover, true);

        // 侧边栏（白底）+ 右侧分隔线 + 底部横分隔线
        FillRoundRect(gdi,
                      RectF((float)g.rcSidebar.left, (float)g.rcSidebar.top,
                            (float)(g.rcSidebar.right - g.rcSidebar.left),
                            (float)(g.rcSidebar.bottom - g.rcSidebar.top)),
                      12 * s, sideBrush);
        {
            Pen div(C_DIVIDER, 1 * s);
            float dx = (float)(g.rcSidebar.right + g.S(9));
            gdi.DrawLine(&div, dx, (float)g.rcSidebar.top, dx,
                         (float)g.rcSidebar.bottom);
            float by = (float)(g.rcSidebar.bottom - g.S(56));
            gdi.DrawLine(&div, (float)g.rcSidebar.left, by,
                         (float)g.rcSidebar.right, by);
        }
        fs::path cur = g.CurrentPath();
        std::wstring curName = cur.empty() ? L"" : cur.filename().wstring();
        if (g.files.empty()) {
            StringFormat center;
            center.SetAlignment(StringAlignmentCenter);
            gdi.DrawString(L"暂无壁纸\n点下方 ＋ 添加素材", -1, &fontSub,
                           RectF((float)g.rcList.left,
                                 (float)(g.rcList.top + g.S(40)),
                                 (float)(g.rcList.right - g.rcList.left),
                                 60 * s),
                           &center, &subBrush);
        }
        int itemH = g.S(48), gap = g.S(6);
        gdi.SetClip(Rect(g.rcList.left, g.rcList.top,
                         g.rcList.right - g.rcList.left,
                         g.rcList.bottom - g.rcList.top));
        for (int i = 0; i < (int)g.files.size(); ++i) {
            int y1 = g.rcList.top + i * (itemH + gap) - g.scroll;
            int y2 = y1 + itemH;
            if (y2 < g.rcList.top || y1 > g.rcList.bottom) continue;
            bool sel = i == g.selected;
            Color bg = C_SIDEBAR;
            if (sel) bg = C_SELECT;
            else if (g.glow[i] > 0.01) bg = LerpColor(C_SIDEBAR, C_HOVER, g.glow[i]);
            SolidBrush itemBrush(bg);
            FillRoundRect(gdi, RectF((float)g.rcList.left, (float)y1,
                                     (float)(g.rcList.right - g.rcList.left),
                                     (float)itemH),
                          12 * s, itemBrush);
            DrawTypeIcon(gdi, (float)(g.rcList.left + g.S(27)),
                         y1 + itemH / 2.0f, KindOf(g.files[i]));
            Font& itemFont = sel ? fontListSel : fontList;
            std::wstring name = Truncate(
                gdi, g.files[i].filename().wstring(), itemFont,
                (float)(g.rcList.right - g.rcList.left - g.S(104)));
            SolidBrush blueBrush(C_BLUE);
            gdi.DrawString(name.c_str(), -1, &itemFont,
                           RectF((float)(g.rcList.left + g.S(54)), (float)y1,
                                 (float)(g.rcList.right - g.rcList.left - g.S(86)),
                                 (float)itemH),
                           &leftFmt, sel ? &blueBrush : &textBrush);
            if (g.files[i].filename().wstring() == curName) {
                SolidBrush dot(C_ACCENT);
                float cx = (float)(g.rcList.right - g.S(18)),
                      cy = y1 + itemH / 2.0f;
                float r = 4.5f * s;
                gdi.FillEllipse(&dot, cx - r, cy - r, r * 2, r * 2);
            }
        }
        gdi.ResetClip();

        // 底部右下计数「N项」
        {
            std::wstring count = std::to_wstring(g.files.size()) + L"项";
            StringFormat rightFmt;
            rightFmt.SetAlignment(StringAlignmentFar);
            rightFmt.SetLineAlignment(StringAlignmentCenter);
            gdi.DrawString(count.c_str(), -1, &fontSub,
                           RectF((float)(g.rcSidebar.right - g.S(76)),
                                 (float)(g.rcSidebar.bottom - g.S(48)),
                                 (float)g.S(64), (float)g.S(40)),
                           &rightFmt, &subBrush);
        }

        // ＋ / 垃圾桶 线稿按钮
        {
            Color c = g.addHover ? C_BLUE : C_SUB;
            Pen pen(c, 2 * s);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            float cx = (g.rcAdd.left + g.rcAdd.right) / 2.0f;
            float cy = (g.rcAdd.top + g.rcAdd.bottom) / 2.0f;
            gdi.DrawLine(&pen, cx, cy - 9 * s, cx, cy + 9 * s);
            gdi.DrawLine(&pen, cx - 9 * s, cy, cx + 9 * s, cy);
        }
        {
            Color c = g.delHover ? C_DANGER : C_SUB;
            Pen pen(c, 2 * s);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            float cx = (g.rcDel.left + g.rcDel.right) / 2.0f;
            float cy = (g.rcDel.top + g.rcDel.bottom) / 2.0f;
            gdi.DrawLine(&pen, cx - 9 * s, cy - 6 * s, cx + 9 * s, cy - 6 * s);
            PointF handle[4] = {{cx - 4 * s, cy - 6 * s}, {cx - 4 * s, cy - 10 * s},
                                {cx + 4 * s, cy - 10 * s}, {cx + 4 * s, cy - 6 * s}};
            gdi.DrawLines(&pen, handle, 4);
            PointF body[4] = {{cx - 7 * s, cy - 6 * s}, {cx - 5 * s, cy + 10 * s},
                              {cx + 5 * s, cy + 10 * s}, {cx + 7 * s, cy - 6 * s}};
            gdi.DrawLines(&pen, body, 4);
            Pen thin(c, 1.6f * s);
            gdi.DrawLine(&thin, cx - 2 * s, cy - 2 * s, cx - 2 * s, cy + 6 * s);
            gdi.DrawLine(&thin, cx + 2 * s, cy - 2 * s, cx + 2 * s, cy + 6 * s);
        }

        // 预览区底色（预览子窗口嵌入前/圆角外露部分）
        SolidBrush previewBrush(C_PREVIEW_BG);
        FillRoundRect(gdi,
                      RectF((float)g.rcPreview.left, (float)g.rcPreview.top,
                            (float)(g.rcPreview.right - g.rcPreview.left),
                            (float)(g.rcPreview.bottom - g.rcPreview.top)),
                      18 * s, previewBrush);
    }
    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---------------------------------------------------------------- 浮层
bool ManagerFocused();
void SyncOverlayVisibility();
void DrawOverlay();

void SetPreview(const fs::path& path);  // 前置声明
void ShowLoading();

void DrawOverlay() {
    if (!g.overlay) return;
    RECT pr = g.rcPreview;
    int w = pr.right - pr.left, h = pr.bottom - pr.top;
    if (w <= 0 || h <= 0) return;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits,
                                   nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(mem, dib);
    {
        Graphics gdi(mem);
        gdi.SetSmoothingMode(SmoothingModeAntiAlias);
        gdi.SetTextRenderingHint(TextRenderingHintAntiAlias);
        gdi.Clear(Color(0, 0, 0, 0));
        float s = (float)g.scale;

        // 边框微光脉冲
        if (g.pulse >= 0) {
            double t = std::abs(1 - 2 * g.pulse);
            Color c = LerpColor(Color(0, 233, 238, 245),
                                Color(200, 16, 185, 129), 1 - t);
            Pen pen(c, 3 * s);
            StrokeRoundRect(gdi, RectF(3 * s, 3 * s, w - 6 * s, h - 6 * s),
                            18 * s, pen);
        }

        // 左上文件名胶囊（黑半透明 + 绿点 + 白字）
        if (g.selected >= 0 && g.selected < (int)g.files.size()) {
            Font fontCap(L"Microsoft YaHei UI", 13 * s, FontStyleRegular,
                         UnitPixel);
            std::wstring name = Truncate(
                gdi, g.files[g.selected].filename().wstring(), fontCap,
                std::min(w * 0.55f, 380 * s));
            RectF box;
            gdi.MeasureString(name.c_str(), -1, &fontCap, PointF(0, 0), &box);
            float pw = box.Width + 44 * s, ph = 34 * s;
            float px = 16 * s, py = 16 * s;
            SolidBrush capBg(Color(150, 10, 16, 24));
            FillRoundRect(gdi, RectF(px, py, pw, ph), ph / 2, capBg);
            SolidBrush dot(C_ACCENT);
            float dr = 4.5f * s;
            gdi.FillEllipse(&dot, px + 15 * s - dr, py + ph / 2 - dr,
                            dr * 2, dr * 2);
            SolidBrush capFg(Color(255, 255, 255, 255));
            StringFormat capFmt;
            capFmt.SetLineAlignment(StringAlignmentCenter);
            gdi.DrawString(name.c_str(), -1, &fontCap,
                           RectF(px + 28 * s, py, pw - 36 * s, ph), &capFmt,
                           &capFg);
        }

        // 右上圆形描边 ☰ 菜单
        float mx = w - 34 * s, my = 34 * s, mr = 20 * s;
        {
            SolidBrush circleBg(g.menuHover ? Color(190, 10, 16, 24)
                                            : Color(110, 10, 16, 24));
            gdi.FillEllipse(&circleBg, mx - mr, my - mr, mr * 2, mr * 2);
            Pen ring(Color(220, 255, 255, 255), 1.6f * s);
            gdi.DrawEllipse(&ring, mx - mr, my - mr, mr * 2, mr * 2);
            Pen pen(Color(255, 255, 255, 255), 2 * s);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            for (float dy : {-5.5f, 0.0f, 5.5f})
                gdi.DrawLine(&pen, mx - 7 * s, my + dy * s, mx + 7 * s,
                             my + dy * s);
        }

        // 加载卡片
        if (g.loading) {
            float cw = 196 * s, ch = 116 * s;
            float x1 = (w - cw) / 2, y1 = (h - ch) / 2;
            SolidBrush shadow(Color(90, 120, 140, 170));
            FillRoundRect(gdi, RectF(x1 + 3 * s, y1 + 5 * s, cw, ch), 14 * s,
                          shadow);
            SolidBrush card(Color(255, 255, 255, 255));
            FillRoundRect(gdi, RectF(x1, y1, cw, ch), 14 * s, card);
            float cx = w / 2.0f, cy = y1 + 42 * s, r = 17 * s;
            Pen ring(Color(255, 219, 229, 243), 4 * s);
            gdi.DrawEllipse(&ring, cx - r, cy - r, r * 2, r * 2);
            Pen arc(C_BLUE, 4 * s);
            arc.SetStartCap(LineCapRound);
            arc.SetEndCap(LineCapRound);
            gdi.DrawArc(&arc, cx - r, cy - r, r * 2, r * 2,
                        (float)g.spin, 110.0f);
            Font font(L"Microsoft YaHei UI", 13.5f * s, FontStyleRegular,
                      UnitPixel);
            SolidBrush textBrush(C_TEXT);
            StringFormat center;
            center.SetAlignment(StringAlignmentCenter);
            gdi.DrawString(L"正在加载…", -1, &font,
                           RectF(x1, y1 + 74 * s, cw, 24 * s), &center,
                           &textBrush);
        }

        float bx = w - 46 * s, by = h - 46 * s;
        // 应用涟漪
        if (g.ripple >= 0) {
            for (int i = 0; i < 2; ++i) {
                double delay = i * 0.25;
                double tt = std::max(0.0, std::min(1.0, (g.ripple - delay) /
                                                            (1 - delay)));
                if (tt <= 0) continue;
                float r = (float)((27 + tt * 52) * s);
                Color c = LerpColor(Color(190, 16, 185, 129),
                                    Color(0, 16, 185, 129), tt);
                Pen pen(c, (3 - i) * s);
                gdi.DrawEllipse(&pen, bx - r, by - r, r * 2, r * 2);
            }
        }

        bool isCurrent = g.selected >= 0 &&
                         g.selected < (int)g.files.size() &&
                         !g.CurrentPath().empty() &&
                         g.files[g.selected].filename() ==
                             g.CurrentPath().filename();
        Font fontTip(L"Microsoft YaHei UI", 12 * s, FontStyleRegular, UnitPixel);
        StringFormat center;
        center.SetAlignment(StringAlignmentCenter);
        center.SetLineAlignment(StringAlignmentCenter);
        auto pill = [&](const std::wstring& text, float slide) {
            RectF box;
            gdi.MeasureString(text.c_str(), -1, &fontTip, PointF(0, 0), &box);
            float tw = box.Width + 28 * s;
            float x2 = bx - 38 * s - slide;
            float x1 = x2 - tw;
            SolidBrush bg(Color(238, 32, 41, 54));
            FillRoundRect(gdi, RectF(x1, by - 16 * s, tw, 32 * s), 16 * s, bg);
            SolidBrush fg(Color(255, 255, 255, 255));
            gdi.DrawString(text.c_str(), -1, &fontTip,
                           RectF(x1, by - 16 * s, tw, 32 * s), &center, &fg);
        };
        if (GetTickCount64() < g.bubbleUntil) {
            pill(g.bubbleText, 0);
        } else if (g.tip > 0.02) {
            pill(isCurrent ? L"已设为当前壁纸" : L"设为壁纸",
                 (float)((1 - g.tip) * 14 * s));
        }

        // 应用按钮（54×54 翡翠绿圆 + 投影 + 白色对勾）
        float r = (float)(27 * g.btnScale * s);
        SolidBrush shadow(Color(90, 6, 40, 30));
        gdi.FillEllipse(&shadow, bx - r, by - r + 5 * s, r * 2, r * 2);
        SolidBrush btnBrush(g.btnHover ? C_ACCENT_DARK : C_ACCENT);
        gdi.FillEllipse(&btnBrush, bx - r, by - r, r * 2, r * 2);
        Pen check(Color(255, 255, 255, 255), 4 * s);
        check.SetStartCap(LineCapRound);
        check.SetEndCap(LineCapRound);
        check.SetLineJoin(LineJoinRound);
        float k = (float)(g.btnScale * s);
        PointF pts[3] = {{bx - 11 * k, by + 0.5f * k},
                         {bx - 3.5f * k, by + 8.5f * k},
                         {bx + 12 * k, by - 8.5f * k}};
        gdi.DrawLines(&check, pts, 3);
    }
    POINT src{0, 0};
    POINT dst{g.rcPreview.left, g.rcPreview.top};
    ClientToScreen(g.hwnd, &dst);
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g.overlay, screen, &dst, &size, mem, &src, 0, &blend,
                        ULW_ALPHA);
    SelectObject(mem, oldBmp);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

bool ManagerFocused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (fg == g.hwnd || fg == g.overlay) return true;
    DWORD pid = WindowPid(fg);
    if (pid == GetCurrentProcessId()) return true;
    return g.previewPid && pid == g.previewPid;
}

// 浮层是独立的顶层分层窗口，位置只在 DrawOverlay 时按预览区左上角设定。
// 主窗口被拖动（WM_MOVE）不会触发重绘，浮层若不跟随就会留在原地、
// 胶囊/菜单/对勾整体溢出到窗口外（2026-12-21 实机反馈，125% 缩放下
// 三元素被平移出窗口右侧）。移动时只需平移浮层窗口本身，分层位图
// 内容不变、无需重绘；尺寸不一致（缩放/改尺寸后）才走 DrawOverlay。
void RepositionOverlay() {
    if (!g.overlay) return;
    int w = g.rcPreview.right - g.rcPreview.left;
    int h = g.rcPreview.bottom - g.rcPreview.top;
    if (w <= 0 || h <= 0) return;
    POINT dst{g.rcPreview.left, g.rcPreview.top};
    ClientToScreen(g.hwnd, &dst);
    RECT wr;
    GetWindowRect(g.overlay, &wr);
    if (wr.right - wr.left != w || wr.bottom - wr.top != h) {
        DrawOverlay();  // 尺寸变了：重绘并按新预览区定位
        return;
    }
    if (wr.left != dst.x || wr.top != dst.y)
        SetWindowPos(g.overlay, HWND_TOP, dst.x, dst.y, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE);
}

void SyncOverlayVisibility() {
    bool want = !g.modalOpen && IsWindowVisible(g.hwnd) &&
                (GetTickCount64() < g.exemptUntil || ManagerFocused());
    if (want && !g.overlayVisible) {
        ShowWindow(g.overlay, SW_SHOWNOACTIVATE);
        g.overlayVisible = true;
        DrawOverlay();
    } else if (!want && g.overlayVisible) {
        ShowWindow(g.overlay, SW_HIDE);
        g.overlayVisible = false;
    } else if (want) {
        // 轮询兜底：任何漏掉的移动（贴靠、恢复、跨屏）200ms 内自愈，
        // 位置无变化时 RepositionOverlay 不做任何调用。
        RepositionOverlay();
        SetWindowPos(g.overlay, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// ---------------------------------------------------------------- 动作
// 热切换：引擎进程存活时只写配置，引擎自己监视 config.json 导航新壁纸，
// 不杀进程、不在 UI 线程 Sleep 等待（旧版每次应用都冷重启 WebView2，是卡顿主因）。
void StartEngine() {
    DWORD old = ReadPid(EnginePidPath());
    if (old && PidAlive(old)) return;  // 已在运行，配置变化由引擎热切换
    SpawnSelf(L"--engine");
}
void StopEngine() {
    DWORD pid = ReadPid(EnginePidPath());
    if (pid && PidAlive(pid)) KillPid(pid);
}
void StartPreview() {
    DWORD old = ReadPid(PreviewPidPath());
    if (old && PidAlive(old)) KillPid(old);
    g.previewHwnd = nullptr;
    SpawnSelf(L"--preview");
}
void StopPreview() {
    DWORD pid = ReadPid(PreviewPidPath());
    if (pid && PidAlive(pid)) KillPid(pid);
}

void ShowLoading() {
    g.loading = true;
    g.loadingUntil = GetTickCount64() + 1250;  // 约 1.25s 后自动消失
    if (g.overlayVisible) DrawOverlay();
}

void FlushPreview() {
    const fs::path& path = g.pendingPreview;
    std::wstring rel;
    if (!path.empty()) {
        rel = fs::relative(path, ExeDir()).wstring();
        std::replace(rel.begin(), rel.end(), L'\\', L'/');
    }
    std::string json = "{\"path\": \"" + JsonEscape(WideToUtf8(rel)) +
                       "\", \"fit\": \"" + JsonEscape(WideToUtf8(g.cfg.fit)) +
                       "\", \"nonce\": " +
                       std::to_string(GetTickCount64()) + "}";
    WriteFileUtf8(PreviewStatePath(), json);
    if (!path.empty()) ShowLoading();
}

void SetPreview(const fs::path& path) {
    g.pendingPreview = path;
    // 150ms 防抖：连点列表/长按方向键时不逐张重载 HTML，只加载停下的那张
    SetTimer(g.hwnd, TIMER_PREVIEW, 150, nullptr);
}

void RefreshList(bool selectCurrent, const std::wstring& selectName = L"") {
    g.files = ListWallpapers();
    if (!selectName.empty()) {
        g.selected = g.files.empty() ? -1 : 0;
        for (int i = 0; i < (int)g.files.size(); ++i)
            if (g.files[i].filename().wstring() == selectName) g.selected = i;
    } else if (selectCurrent) {
        g.selected = g.files.empty() ? -1 : 0;
        fs::path cur = g.CurrentPath();
        if (!cur.empty())
            for (int i = 0; i < (int)g.files.size(); ++i)
                if (g.files[i].filename() == cur.filename()) g.selected = i;
    } else if (g.selected >= (int)g.files.size()) {
        g.selected = (int)g.files.size() - 1;
    }
    int total = (int)g.files.size() * (g.S(48) + g.S(6)) + g.S(16);
    int view = g.rcList.bottom - g.rcList.top;
    g.scroll = std::max(0, std::min(g.scroll, std::max(0, total - view)));
    InvalidateRect(g.hwnd, nullptr, FALSE);
    SetPreview(g.selected >= 0 ? g.files[g.selected] : fs::path{});
}

void ApplySelected() {
    if (g.selected < 0 || g.selected >= (int)g.files.size()) return;
    std::wstring rel =
        fs::relative(g.files[g.selected], ExeDir()).wstring();
    std::replace(rel.begin(), rel.end(), L'\\', L'/');
    g.cfg.wallpaper = rel;
    SaveConfig(g.cfg);
    StartEngine();
    InvalidateRect(g.hwnd, nullptr, FALSE);
    ULONGLONG now = GetTickCount64();
    g.applyStart = now;
    g.bubbleText = L"壁纸正在加载…";
    g.bubbleUntil = now + 4000;
    g.exemptUntil = now + 4600;  // 引擎重启抢焦点也不丢提示
    SyncOverlayVisibility();
    DrawOverlay();
}

void SetFit(const std::wstring& fit) {
    if (g.cfg.fit == fit) return;
    g.cfg.fit = fit;
    SaveConfig(g.cfg);
    if (!g.CurrentPath().empty()) StartEngine();
    if (g.selected >= 0) SetPreview(g.files[g.selected]);
}

// ---------------------------------------------------------------- 锁屏壁纸
// 锁屏只支持静态图片：图片素材直接用原文件；视频/HTML/GIF/WEBP 截取当前
// 预览画面存为程序目录 lockscreen.png。设置走 WinRT
// Windows.System.UserProfile.LockScreen.SetImageFileAsync——mingw 无
// C++/WinRT 头文件，改由隐藏 PowerShell 子进程执行 WinRT 投影脚本
// （-EncodedCommand 传脚本，路径单引号转义，中文路径无碍），
// 以退出码判断成败。后台线程执行，不阻塞界面。
void ShowBubble(const std::wstring& text, ULONGLONG ms) {
    ULONGLONG now = GetTickCount64();
    g.bubbleText = text;
    g.bubbleUntil = now + ms;
    g.exemptUntil = now + ms + 600;
    SyncOverlayVisibility();
    if (g.overlayVisible) DrawOverlay();
}

bool SavePngEncoderClsid(CLSID& clsid) {
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (!size) return false;
    std::vector<BYTE> buf(size);
    auto* info = (ImageCodecInfo*)buf.data();
    if (GetImageEncoders(num, size, info) != Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(info[i].MimeType, L"image/png") == 0) {
            clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

// 截取预览区当前画面为位图（UI 线程只做 BitBlt，PNG 编码移后台线程）。
// 先藏浮层，避免把菜单/对勾按钮截进去；DwmFlush 等合成器刷新代替固定 Sleep。
HBITMAP CapturePreviewBitmap() {
    RECT pr = g.rcPreview;
    int w = pr.right - pr.left, h = pr.bottom - pr.top;
    if (w <= 0 || h <= 0 || !g.previewHwnd) return nullptr;
    POINT tl{pr.left, pr.top};
    ClientToScreen(g.hwnd, &tl);
    bool wasVisible = g.overlayVisible;
    if (wasVisible) {
        ShowWindow(g.overlay, SW_HIDE);
        g.overlayVisible = false;
        DwmFlush();
    }
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, tl.x, tl.y,
                     SRCCOPY | CAPTUREBLT);
    SelectObject(mem, oldBmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (wasVisible) SyncOverlayVisibility();
    if (!ok) { DeleteObject(bmp); return nullptr; }
    return bmp;
}

// 后台线程调用：PNG 编码（本线程单独 GdiplusStartup，GDI+ 对象不跨线程共用）
bool SaveBitmapPng(HBITMAP bmp, const fs::path& dest) {
    ULONG_PTR token = 0;
    GdiplusStartupInput input;
    if (GdiplusStartup(&token, &input, nullptr) != Ok) return false;
    CLSID clsid;
    bool saved = false;
    if (SavePngEncoderClsid(clsid)) {
        Bitmap img(bmp, nullptr);
        saved = img.Save(dest.c_str(), &clsid, nullptr) == Ok;
    }
    GdiplusShutdown(token);
    return saved;
}

std::wstring Base64Utf16(const std::wstring& text) {
    static const char* table =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const BYTE* data = (const BYTE*)text.data();
    size_t len = text.size() * sizeof(wchar_t);
    std::wstring out;
    for (size_t i = 0; i < len; i += 3) {
        DWORD v = (DWORD)data[i] << 16;
        if (i + 1 < len) v |= (DWORD)data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        out += (wchar_t)table[(v >> 18) & 63];
        out += (wchar_t)table[(v >> 12) & 63];
        out += i + 1 < len ? (wchar_t)table[(v >> 6) & 63] : L'=';
        out += i + 2 < len ? (wchar_t)table[v & 63] : L'=';
    }
    return out;
}

// 后台线程调用：隐藏 PowerShell 执行 WinRT 锁屏设置，30 秒超时。
bool RunLockScreenScript(const fs::path& image) {
    std::wstring path = fs::absolute(image).wstring();
    std::wstring escaped;
    for (wchar_t c : path) {
        if (c == L'\'') escaped += L"''";
        else escaped += c;
    }
    std::wstring script =
        L"$ErrorActionPreference='Stop'\n"
        L"try {\n"
        L"Add-Type -AssemblyName System.Runtime.WindowsRuntime\n"
        L"$null=[Windows.Storage.StorageFile,Windows.Storage,"
        L"ContentType=WindowsRuntime]\n"
        L"$null=[Windows.System.UserProfile.LockScreen,"
        L"Windows.System.UserProfile,ContentType=WindowsRuntime]\n"
        L"$methods=[System.WindowsRuntimeSystemExtensions].GetMethods()\n"
        L"$asTaskOp=$methods|Where-Object{$_.Name -eq 'AsTask' -and "
        L"$_.GetParameters().Count -eq 1 -and "
        L"$_.GetParameters()[0].ParameterType.Name -eq "
        L"'IAsyncOperation`1'}|Select-Object -First 1\n"
        L"$asTaskAct=$methods|Where-Object{$_.Name -eq 'AsTask' -and "
        L"$_.GetParameters().Count -eq 1 -and "
        L"$_.GetParameters()[0].ParameterType.Name -eq "
        L"'IAsyncAction'}|Select-Object -First 1\n"
        L"$op=[Windows.Storage.StorageFile]::GetFileFromPathAsync('" +
        escaped +
        L"')\n"
        L"$file=$asTaskOp.MakeGenericMethod([Windows.Storage.StorageFile])"
        L".Invoke($null,@($op)).GetAwaiter().GetResult()\n"
        L"$op2=[Windows.System.UserProfile.LockScreen]::"
        L"SetImageFileAsync($file)\n"
        L"$asTaskAct.Invoke($null,@($op2)).GetAwaiter().GetResult()\n"
        L"exit 0\n"
        L"} catch { exit 1 }\n";
    std::wstring cmd =
        L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass "
        L"-WindowStyle Hidden -EncodedCommand " + Base64Utf16(script);
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, ExeDir().c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    DWORD wait = WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    return wait == WAIT_OBJECT_0 && code == 0;
}

void SetLockScreen() {
    if (g.selected < 0 || g.selected >= (int)g.files.size()) return;
    fs::path src = g.files[g.selected];
    std::wstring ext = ToLower(src.extension().wstring());
    ShowBubble(L"正在设置锁屏壁纸…", 8000);  // 先反馈，再做重活
    HWND hwnd = g.hwnd;
    if (ext == L".jpg" || ext == L".jpeg" || ext == L".png" ||
        ext == L".bmp") {
        std::thread([src, hwnd] {
            bool ok = RunLockScreenScript(src);
            PostMessageW(hwnd, WM_LOCKSCREEN_DONE, ok ? 1 : 0, 0);
        }).detach();
        return;
    }
    HBITMAP bmp = CapturePreviewBitmap();
    if (!bmp) {
        g.bubbleUntil = 0;
        g.modalOpen = true;
        SyncOverlayVisibility();
        MessageBoxW(g.hwnd,
                    L"截取预览画面失败，锁屏壁纸未设置。\n"
                    L"请等预览正常显示后再试一次。",
                    L"设为锁屏壁纸", MB_OK | MB_ICONWARNING);
        g.modalOpen = false;
        SyncOverlayVisibility();
        return;
    }
    fs::path image = ExeDir() / L"lockscreen.png";
    std::thread([bmp, image, hwnd] {
        bool ok = SaveBitmapPng(bmp, image);
        DeleteObject(bmp);
        if (ok) ok = RunLockScreenScript(image);
        PostMessageW(hwnd, WM_LOCKSCREEN_DONE, ok ? 1 : 0, 0);
    }).detach();
}

void AddFiles() {
    std::vector<wchar_t> buf(65536, 0);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter =
        L"壁纸素材\0*.html;*.htm;*.mp4;*.webm;*.mkv;*.avi;*.mov;*.jpg;"
        L"*.jpeg;*.png;*.gif;*.webp;*.bmp\0所有文件\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.lpstrTitle = L"添加壁纸";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
    g.modalOpen = true;
    SyncOverlayVisibility();
    BOOL ok = GetOpenFileNameW(&ofn);
    g.modalOpen = false;
    SyncOverlayVisibility();
    if (!ok) return;
    std::vector<fs::path> picked;
    const wchar_t* p = buf.data();
    std::wstring first = p;
    p += first.size() + 1;
    if (*p == L'\0') {
        picked.push_back(first);
    } else {
        while (*p) {
            std::wstring name = p;
            picked.push_back(fs::path(first) / name);
            p += name.size() + 1;
        }
    }
    std::wstring firstAdded;
    for (auto& src : picked) {
        if (KindOf(src) == MediaKind::None) continue;
        fs::path dest = UniqueDest(src.filename().wstring());
        std::error_code ec;
        if (fs::copy_file(src, dest, ec) && firstAdded.empty())
            firstAdded = dest.filename().wstring();
    }
    if (!firstAdded.empty()) RefreshList(false, firstAdded);
}

void DeleteSelected() {
    if (g.selected < 0 || g.selected >= (int)g.files.size()) return;
    fs::path path = g.files[g.selected];
    std::wstring msg = L"删除壁纸「" + path.filename().wstring() +
                       L"」？\n此操作不可撤销。";
    g.modalOpen = true;
    SyncOverlayVisibility();
    int r = MessageBoxW(g.hwnd, msg.c_str(), L"删除壁纸",
                        MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
    g.modalOpen = false;
    SyncOverlayVisibility();
    if (r != IDOK) return;
    bool wasCurrent = !g.CurrentPath().empty() &&
                      g.CurrentPath().filename() == path.filename();
    std::error_code ec;
    if (!fs::remove(path, ec)) return;
    if (wasCurrent) {
        g.cfg.wallpaper = L"";
        SaveConfig(g.cfg);
        StopEngine();
    }
    int keep = std::min(g.selected, (int)g.files.size() - 2);
    g.files = ListWallpapers();
    g.selected = g.files.empty() ? -1 : std::max(0, keep);
    InvalidateRect(g.hwnd, nullptr, FALSE);
    SetPreview(g.selected >= 0 ? g.files[g.selected] : fs::path{});
}

// ---------------------------------------------------------------- 托盘 / 窗口
HICON MakeTrayIcon() {
    Bitmap bmp(32, 32, PixelFormat32bppARGB);
    Graphics gdi(&bmp);
    gdi.SetSmoothingMode(SmoothingModeAntiAlias);
    gdi.Clear(Color(0, 0, 0, 0));
    SolidBrush blue(Color(255, 37, 99, 235));
    gdi.FillEllipse(&blue, 1.0f, 1.0f, 30.0f, 30.0f);
    Pen check(Color(255, 255, 255, 255), 3.4f);
    check.SetStartCap(LineCapRound);
    check.SetEndCap(LineCapRound);
    check.SetLineJoin(LineJoinRound);
    PointF pts[3] = {{8, 17}, {14, 23}, {24, 10}};
    gdi.DrawLines(&check, pts, 3);
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

void TrayShow() {
    if (g.trayVisible) return;
    if (!g.trayIcon) g.trayIcon = MakeTrayIcon();
    g.trayData = {};
    g.trayData.cbSize = sizeof(g.trayData);
    g.trayData.hWnd = g.hwnd;
    g.trayData.uID = 1;
    g.trayData.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g.trayData.uCallbackMessage = WM_TRAYICON;
    g.trayData.hIcon = g.trayIcon;
    wcscpy_s(g.trayData.szTip, L"动态壁纸");
    Shell_NotifyIconW(NIM_ADD, &g.trayData);
    g.trayVisible = true;
}
void TrayHide() {
    if (!g.trayVisible) return;
    Shell_NotifyIconW(NIM_DELETE, &g.trayData);
    g.trayVisible = false;
}
void MinimizeToTray() {
    ShowWindow(g.overlay, SW_HIDE);
    g.overlayVisible = false;
    ShowWindow(g.hwnd, SW_HIDE);
    TrayShow();
}
void RestoreFromTray() {
    TrayHide();
    ShowWindow(g.hwnd, SW_SHOW);
    SetForegroundWindow(g.hwnd);
    SyncOverlayVisibility();
}
void ExitApp() {
    TrayHide();
    StopPreview();
    StopEngine();
    DestroyWindow(g.hwnd);
}

// ---------------------------------------------------------------- 动画 / 轮询
void AnimTick() {
    ULONGLONG now = GetTickCount64();
    bool mainDirty = false, overlayDirty = false;
    // 列表 hover 渐变
    for (int i = 0; i < (int)g.files.size(); ++i) {
        double target = (i == g.hoverIdx && i != g.selected) ? 1.0 : 0.0;
        double cur = g.glow[i];
        if (std::abs(cur - target) > 0.02) {
            g.glow[i] = cur + (target - cur) * 0.35;
            mainDirty = true;
        } else if (cur != target) {
            g.glow[i] = target;
            mainDirty = true;
        }
    }
    // 悬浮提示滑出
    double tipTarget = g.btnHover ? 1.0 : 0.0;
    if (std::abs(g.tip - tipTarget) > 0.03) {
        g.tip += (tipTarget - g.tip) * 0.4;
        overlayDirty = true;
    } else if (g.tip != tipTarget) {
        g.tip = tipTarget;
        overlayDirty = true;
    }
    // 加载旋转 + 到期消失（隔帧重绘，30fps 足够，少抢 WebView2 的渲染资源）
    static int spinFrame = 0;
    if (g.loading) {
        if ((++spinFrame & 1) == 0) {
            g.spin = std::fmod(g.spin + 28, 360.0);
            overlayDirty = true;
        }
        if (now >= g.loadingUntil) {
            g.loading = false;
            overlayDirty = true;
        }
    }
    // 应用三段动画
    if (g.applyStart) {
        double t = (now - g.applyStart) / 1000.0;
        if (t < 0.24) {
            double phase = t / 0.24;
            g.btnScale = 1 - 0.14 * std::sin(phase * 3.14159) +
                         0.05 * std::sin(phase * 6.28318);
        } else {
            g.btnScale = 1.0;
        }
        g.ripple = t < 0.75 ? std::min(1.0, t / 0.7) : -1;
        g.pulse = (t >= 0.1 && t < 1.05)
                      ? std::min(1.0, (t - 0.1) / 0.9)
                      : -1;
        // 动画约 1.1s 结束，之后只剩静态气泡：不再 60fps 全量重绘浮层
        // （旧版整整 4 秒每帧重绘，与桌面 HTML 渲染抢 CPU，是应用时卡顿主因之一）
        if (t < 1.15) overlayDirty = true;
        if (t >= 4.05) {  // 气泡到期
            g.applyStart = 0;
            g.btnScale = 1.0;
            g.ripple = g.pulse = -1;
            overlayDirty = true;
        }
    }
    bool bubbleNow = now < g.bubbleUntil;
    if (bubbleNow != g.bubbleShown) {
        g.bubbleShown = bubbleNow;
        overlayDirty = true;
    }
    if (mainDirty) InvalidateRect(g.hwnd, &g.rcList, FALSE);
    if (overlayDirty && g.overlayVisible) DrawOverlay();
}

void PollPreviewEmbed() {
    if (g.previewHwnd && !IsWindow(g.previewHwnd)) g.previewHwnd = nullptr;
    if (!g.previewHwnd) {
        DWORD pid = ReadPid(PreviewPidPath());
        g.previewPid = pid;
        HWND hwnd = FindWindowW(nullptr, kPreviewTitle);
        if (hwnd && pid && WindowPid(hwnd) == pid) {
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            style = (style & ~WS_POPUP) | WS_CHILD | WS_VISIBLE;
            SetWindowLongPtrW(hwnd, GWL_STYLE, style);
            SetParent(hwnd, g.previewHost);
            g.previewHwnd = hwnd;
            g.previewSize = {0, 0};
        }
    }
    if (g.previewHwnd) {
        RECT rc;
        GetClientRect(g.previewHost, &rc);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w > 0 && h > 0 &&
            (w != g.previewSize.cx || h != g.previewSize.cy)) {
            g.previewSize = {w, h};
            SetWindowPos(g.previewHwnd, nullptr, 0, 0, w, h,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED |
                             SWP_SHOWWINDOW);
            SetRoundedRegion(g.previewHwnd, w, h, g.S(18));
        }
    }
}

int ItemAt(int y) {
    int itemH = g.S(48), gap = g.S(6);
    int idx = (y - g.rcList.top + g.scroll) / (itemH + gap);
    if (idx < 0 || idx >= (int)g.files.size()) return -1;
    int top = g.rcList.top + idx * (itemH + gap) - g.scroll;
    return (y >= top && y <= top + itemH) ? idx : -1;
}
bool InRect(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

// ---------------------------------------------------------------- 浮层窗口过程
LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    int w = g.rcPreview.right - g.rcPreview.left;
    int h = g.rcPreview.bottom - g.rcPreview.top;
    float s = (float)g.scale;
    float bx = w - 46 * s, by = h - 46 * s;
    auto hitBtn = [&] {
        return (x - bx) * (x - bx) + (y - by) * (y - by) <=
               (29 * s) * (29 * s);
    };
    auto hitMenu = [&] {
        float dx = x - (w - 34 * s), dy = y - 34 * s;
        return dx * dx + dy * dy <= (22 * s) * (22 * s);
    };
    switch (msg) {
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        bool b = hitBtn(), m = hitMenu();
        if (b != g.btnHover || m != g.menuHover) {
            g.btnHover = b;
            g.menuHover = m;
            SetCursor(LoadCursorW(nullptr,
                                  (b || m) ? IDC_HAND : IDC_ARROW));
            DrawOverlay();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.btnHover = g.menuHover = false;
        DrawOverlay();
        return 0;
    case WM_LBUTTONDOWN:
        if (hitBtn()) {
            ApplySelected();
        } else if (hitMenu()) {
            HMENU menu = CreatePopupMenu();
            bool cover = g.cfg.fit == L"cover";
            AppendMenuW(menu, MF_STRING | (cover ? MF_CHECKED : 0),
                        CMD_FIT_COVER, L"铺满屏幕");
            AppendMenuW(menu, MF_STRING | (!cover ? MF_CHECKED : 0),
                        CMD_FIT_CONTAIN, L"完整显示");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, CMD_LOCKSCREEN, L"设为锁屏壁纸");
            POINT pt{g.rcPreview.right - g.S(34), g.rcPreview.top + g.S(60)};
            ClientToScreen(g.hwnd, &pt);
            SetForegroundWindow(g.hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN,
                                     pt.x, pt.y, 0, g.hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd == CMD_FIT_COVER) SetFit(L"cover");
            if (cmd == CMD_FIT_CONTAIN) SetFit(L"contain");
            if (cmd == CMD_LOCKSCREEN) SetLockScreen();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- 主窗口过程
LRESULT CALLBACK ManagerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintMain(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        Layout();
        {
            RECT rc;
            GetClientRect(hwnd, &rc);
            SetRoundedRegion(hwnd, rc.right, rc.bottom, g.S(18));
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g.overlayVisible) DrawOverlay();
        return 0;
    case WM_MOVE:
        // 拖动主窗口时浮层同步平移，胶囊/菜单/对勾始终锚在预览区内
        if (g.overlayVisible) RepositionOverlay();
        return 0;
    case WM_DPICHANGED: {
        g.scale = HIWORD(wp) / 96.0;
        RECT* suggested = (RECT*)lp;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        // 尺寸没变时不会有 WM_SIZE，显式按新 scale 重排并重绘浮层，
        // 保证任意 DPI 下三元素位置与点击热区一致
        Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g.overlayVisible) DrawOverlay();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize = {g.S(820), g.S(520)};
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
        ScreenToClient(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int m = g.S(7);
        bool left = pt.x < m, right = pt.x >= rc.right - m;
        bool top = pt.y < m, bottom = pt.y >= rc.bottom - m;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        if (InRect(g.rcTitle, pt.x, pt.y) &&
            !InRect(g.rcMin, pt.x, pt.y) && !InRect(g.rcClose, pt.x, pt.y))
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        bool dirty = false;
        auto upd = [&](bool& field, bool value) {
            if (field != value) { field = value; dirty = true; }
        };
        upd(g.minHover, InRect(g.rcMin, x, y));
        upd(g.closeHover, InRect(g.rcClose, x, y));
        upd(g.addHover, InRect(g.rcAdd, x, y));
        upd(g.delHover, InRect(g.rcDel, x, y));
        int idx = InRect(g.rcList, x, y) ? ItemAt(y) : -1;
        if (idx != g.hoverIdx) g.hoverIdx = idx;
        bool hand = g.minHover || g.closeHover || g.addHover || g.delHover ||
                    idx >= 0;
        SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
        if (dirty) {  // 只重绘标题栏与侧栏底部按钮区，不整窗重绘
            InvalidateRect(hwnd, &g.rcTitle, FALSE);
            RECT btns{g.rcAdd.left, g.rcAdd.top, g.rcDel.right, g.rcDel.bottom};
            InvalidateRect(hwnd, &btns, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.minHover = g.closeHover = g.addHover = g.delHover = false;
        g.hoverIdx = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (InRect(g.rcClose, x, y)) { ExitApp(); return 0; }
        if (InRect(g.rcMin, x, y)) { MinimizeToTray(); return 0; }
        if (InRect(g.rcAdd, x, y)) { AddFiles(); return 0; }
        if (InRect(g.rcDel, x, y)) { DeleteSelected(); return 0; }
        if (InRect(g.rcList, x, y)) {
            int idx = ItemAt(y);
            if (idx >= 0 && idx != g.selected) {
                g.selected = idx;
                InvalidateRect(hwnd, nullptr, FALSE);
                if (g.overlayVisible) DrawOverlay();  // 胶囊文件名立即跟随
                SetPreview(g.files[idx]);
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
        ScreenToClient(hwnd, &pt);
        if (InRect(g.rcSidebar, pt.x, pt.y)) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            g.scroll -= delta / 120 * g.S(36);
            int total = (int)g.files.size() * (g.S(48) + g.S(6)) + g.S(16);
            int view = g.rcList.bottom - g.rcList.top;
            g.scroll = std::max(0, std::min(g.scroll,
                                            std::max(0, total - view)));
            InvalidateRect(hwnd, &g.rcList, FALSE);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if ((wp == VK_UP || wp == VK_DOWN) && !g.files.empty()) {
            int idx = std::max(0, std::min((int)g.files.size() - 1,
                                           g.selected + (wp == VK_DOWN ? 1 : -1)));
            if (idx != g.selected) {
                g.selected = idx;
                InvalidateRect(hwnd, nullptr, FALSE);
                if (g.overlayVisible) DrawOverlay();  // 胶囊文件名立即跟随
                SetPreview(g.files[idx]);
            }
        }
        return 0;
    case WM_TIMER:
        if (wp == TIMER_ANIM) AnimTick();
        else if (wp == TIMER_PREVIEW) {
            KillTimer(hwnd, TIMER_PREVIEW);
            FlushPreview();
        }
        else if (wp == TIMER_POLL) SyncOverlayVisibility();
        else if (wp == TIMER_EMBED) PollPreviewEmbed();
        else if (wp == TIMER_FOLDER) {
            auto now = ListWallpapers();
            bool same = now.size() == g.files.size();
            if (same)
                for (size_t i = 0; i < now.size(); ++i)
                    if (now[i].filename() != g.files[i].filename()) same = false;
            if (!same) {
                std::wstring sel =
                    (g.selected >= 0 && g.selected < (int)g.files.size())
                        ? g.files[g.selected].filename().wstring()
                        : L"";
                RefreshList(false, sel);
            }
        }
        return 0;
    case WM_ACTIVATEAPP:
        SyncOverlayVisibility();
        return 0;
    case WM_TRAYICON:
        if (LOWORD(lp) == WM_LBUTTONDBLCLK) {
            RestoreFromTray();
        } else if (LOWORD(lp) == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, CMD_SHOW, L"显示主界面");
            AppendMenuW(menu, MF_STRING, CMD_EXIT, L"退出");
            POINT pt;
            GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                     pt.x, pt.y, 0, hwnd, nullptr);
            PostMessageW(hwnd, WM_NULL, 0, 0);
            DestroyMenu(menu);
            if (cmd == CMD_SHOW) RestoreFromTray();
            if (cmd == CMD_EXIT) ExitApp();
        }
        return 0;
    case WM_LOCKSCREEN_DONE:
        if (wp) {
            ShowBubble(L"已设为锁屏壁纸", 4000);
        } else {
            g.bubbleUntil = 0;
            g.modalOpen = true;
            SyncOverlayVisibility();
            MessageBoxW(hwnd,
                        L"锁屏壁纸设置失败。\n"
                        L"可能原因：系统版本过低（需 Win10/11）、"
                        L"组策略禁用了锁屏更换，或图片文件不可读。\n"
                        L"桌面壁纸不受影响。",
                        L"设为锁屏壁纸", MB_OK | MB_ICONWARNING);
            g.modalOpen = false;
            SyncOverlayVisibility();
        }
        return 0;
    case WM_CLOSE:
        ExitApp();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int RunManager() {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"LiveWallpaperManagerMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(nullptr, kManagerTitle);
        if (existing) {
            ShowWindow(existing, SW_SHOW);
            SetForegroundWindow(existing);
        }
        return 0;
    }
    (void)mutex;
    std::error_code ec;
    fs::create_directories(WallpapersDir(), ec);

    ULONG_PTR gdiplusToken = 0;
    GdiplusStartupInput gdiplusInput;
    GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = ManagerProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LiveWallpaperManagerClass";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    WNDCLASSW oc = {};
    oc.lpfnWndProc = OverlayProc;
    oc.hInstance = inst;
    oc.lpszClassName = L"LiveWallpaperOverlayClass";
    oc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&oc);
    WNDCLASSW hc = {};
    hc.lpfnWndProc = DefWindowProcW;
    hc.hInstance = inst;
    hc.lpszClassName = L"LiveWallpaperPreviewHostClass";
    hc.hbrBackground = CreateSolidBrush(RGB(13, 36, 34));
    RegisterClassW(&hc);

    g.cfg = LoadConfig();
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    // 先以 96dpi 尺寸创建，拿到窗口 DPI 后再缩放
    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, kManagerTitle,
                             WS_POPUP | WS_CLIPCHILDREN,
                             (sw - 1020) / 2, (sh - 640) / 2, 1020, 640,
                             nullptr, nullptr, inst, nullptr);
    if (!g.hwnd) return 1;
    UINT dpi = GetDpiForWindow(g.hwnd);
    g.scale = dpi ? dpi / 96.0 : 1.0;
    if (g.scale != 1.0) {
        int w = g.S(1020), h = g.S(640);
        SetWindowPos(g.hwnd, nullptr, (sw - w) / 2, (sh - h) / 2, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    g.previewHost = CreateWindowExW(
        0, hc.lpszClassName, nullptr,
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, g.hwnd,
        nullptr, inst, nullptr);
    g.overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        oc.lpszClassName, nullptr, WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
        inst, nullptr);

    Layout();
    // 先拉起预览/引擎进程让 WebView2 环境并行冷启动，再显示窗口，缩短首帧等待
    StartPreview();
    if (g.cfg.autostart && !g.CurrentPath().empty()) StartEngine();
    ShowWindow(g.hwnd, SW_SHOW);
    SetForegroundWindow(g.hwnd);
    RefreshList(true);

    SetTimer(g.hwnd, TIMER_ANIM, 16, nullptr);
    SetTimer(g.hwnd, TIMER_POLL, 200, nullptr);
    SetTimer(g.hwnd, TIMER_EMBED, 120, nullptr);
    SetTimer(g.hwnd, TIMER_FOLDER, 2000, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(gdiplusToken);
    return 0;
}
