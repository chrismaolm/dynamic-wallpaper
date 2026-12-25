#pragma once
// WebView2 宿主封装：环境/控制器异步创建、导航、尺寸同步。
// 不依赖 WRL，COM 回调接口手写引用计数。
#include <windows.h>
#include <wrl/client.h>
#include <functional>
#include <string>
#include "WebView2.h"

using Microsoft::WRL::ComPtr;

// MinGW 下 WebView2 接口 GUID 需手动定义（取自 WebView2.h 的 MIDL_INTERFACE）
inline const GUID IID_EnvCompletedHandler =
    {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
inline const GUID IID_CtrlCompletedHandler =
    {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
inline const GUID IID_Controller2 =
    {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};
inline const GUID IID_Controller3 =
    {0xf9614724, 0x5d2b, 0x41dc, {0xae, 0xf7, 0x73, 0xd6, 0x2b, 0x51, 0x54, 0x3b}};
inline const GUID IID_AddScriptHandler =
    {0xb99369f3, 0x9b11, 0x47b5, {0xbc, 0x6f, 0x8e, 0x78, 0x95, 0xfc, 0xea, 0x17}};

// 通用完成回调处理器基类
template <typename TInterface, typename TArgs>
class CompletedHandler : public TInterface {
public:
    using Callback = std::function<HRESULT(HRESULT, TArgs*)>;
    CompletedHandler(const GUID& iid, Callback cb)
        : iid_(iid), cb_(std::move(cb)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == iid_) {
            *ppv = static_cast<TInterface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)InterlockedIncrement(&ref_);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, TArgs* args) override {
        return cb_(result, args);
    }
private:
    GUID iid_;
    Callback cb_;
    LONG ref_ = 1;
};

class WebViewHost {
public:
    // bgColor: 首帧前背景色（ARGB），避免黑/白闪
    void Init(HWND hwnd, const std::wstring& userDataDir, DWORD bgColor,
              std::function<void()> onReady) {
        hwnd_ = hwnd;
        bgColor_ = bgColor;
        onReady_ = std::move(onReady);
        auto handler = new CompletedHandler<
            ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
            ICoreWebView2Environment>(
            IID_EnvCompletedHandler,
            [this](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(hr) || !env) return S_OK;
                env_ = env;
                auto ctrlHandler = new CompletedHandler<
                    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                    ICoreWebView2Controller>(
                    IID_CtrlCompletedHandler,
                    [this](HRESULT hr2,
                           ICoreWebView2Controller* ctrl) -> HRESULT {
                        if (FAILED(hr2) || !ctrl) return S_OK;
                        controller_ = ctrl;
                        controller_->get_CoreWebView2(&webview_);
                        ApplySettings();
                        AddFrameCapScript();
                        ResizeToClient();
                        controller_->put_IsVisible(TRUE);
                        ready_ = true;
                        if (!pendingUrl_.empty()) Navigate(pendingUrl_);
                        if (onReady_) onReady_();
                        return S_OK;
                    });
                env_->CreateCoreWebView2Controller(hwnd_, ctrlHandler);
                ctrlHandler->Release();
                return S_OK;
            });
        CreateCoreWebView2EnvironmentWithOptions(
            nullptr, userDataDir.c_str(), nullptr, handler);
        handler->Release();
    }

    void Navigate(const std::wstring& url) {
        if (!ready_) { pendingUrl_ = url; return; }
        if (webview_) webview_->Navigate(url.c_str());
    }

    void ResizeToClient() {
        if (!controller_) return;
        RECT rc;
        GetClientRect(hwnd_, &rc);
        controller_->put_Bounds(rc);
    }

    bool Ready() const { return ready_; }

    // 隐藏时 WebView2 停止渲染/合成（预览窗口被最小化到托盘时省一整份 HTML 渲染）
    void SetVisible(bool visible) {
        if (controller_) controller_->put_IsVisible(visible ? TRUE : FALSE);
    }

    void Close() {
        if (controller_) controller_->Close();
        webview_.Reset();
        controller_.Reset();
        env_.Reset();
        ready_ = false;
    }

private:
    void ApplySettings() {
        ComPtr<ICoreWebView2Settings> settings;
        if (webview_ && SUCCEEDED(webview_->get_Settings(&settings))) {
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->put_AreDevToolsEnabled(FALSE);
        }
        ComPtr<ICoreWebView2Controller2> ctrl2;
        if (controller_ &&
            SUCCEEDED(controller_->QueryInterface(IID_Controller2,
                                                  (void**)&ctrl2))) {
            COREWEBVIEW2_COLOR c;
            c.A = (BYTE)(bgColor_ >> 24);
            c.R = (BYTE)(bgColor_ >> 16);
            c.G = (BYTE)(bgColor_ >> 8);
            c.B = (BYTE)(bgColor_);
            ctrl2->put_DefaultBackgroundColor(c);
        }
        // 窗口尺寸已是物理像素：光栅化缩放固定 1.0，避免 125%/150% DPI 下
        // WebView2 再放大一层超分辨率渲染（全屏引擎像素量翻倍，是桌面卡顿主因之一）
        ComPtr<ICoreWebView2Controller3> ctrl3;
        if (controller_ &&
            SUCCEEDED(controller_->QueryInterface(IID_Controller3,
                                                  (void**)&ctrl3))) {
            ctrl3->put_ShouldDetectMonitorScaleChanges(FALSE);
            ctrl3->put_RasterizationScale(1.0);
        }
    }

    // 给所有 frame（含壁纸 iframe）注入 rAF 帧率上限约 60fps：
    // 高刷新率屏幕上全屏 HTML 动画按 144/165fps 跑是桌面卡顿的常见来源；
    // 60Hz 屏幕无影响，视觉平滑度基本不变。
    void AddFrameCapScript() {
        if (!webview_) return;
        static const wchar_t* kScript =
            L"(()=>{const raf=window.requestAnimationFrame.bind(window);"
            L"let last=0;"
            L"window.requestAnimationFrame=cb=>raf(t=>{"
            L"if(t-last>=15.5){last=t;cb(t);}"
            L"else{window.requestAnimationFrame(cb);}});})();";
        auto handler = new CompletedHandler<
            ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler,
            const wchar_t>(
            IID_AddScriptHandler,
            [](HRESULT, const wchar_t*) -> HRESULT { return S_OK; });
        webview_->AddScriptToExecuteOnDocumentCreated(kScript, handler);
        handler->Release();
    }

    HWND hwnd_ = nullptr;
    DWORD bgColor_ = 0xFF101418;
    bool ready_ = false;
    std::wstring pendingUrl_;
    std::function<void()> onReady_;
    ComPtr<ICoreWebView2Environment> env_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> webview_;
};
