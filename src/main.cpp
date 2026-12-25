// 动态壁纸工具（C++ 原生版）入口：单 exe 三模式
//   wallpaper.exe            管理器界面
//   wallpaper.exe --engine   桌面壁纸引擎（管理器拉起）
//   wallpaper.exe --preview  预览渲染（管理器拉起）
//   wallpaper.exe --stop     停止引擎与预览（紧急停止）
#include "common.h"

int RunManager();
int RunEngine();
int RunPreview();

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    SetDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring cmd = GetCommandLineW();
    int rc = 0;
    if (cmd.find(L"--engine") != std::wstring::npos) {
        rc = RunEngine();
    } else if (cmd.find(L"--preview") != std::wstring::npos) {
        rc = RunPreview();
    } else if (cmd.find(L"--stop") != std::wstring::npos) {
        KillPid(ReadPid(EnginePidPath()));
        KillPid(ReadPid(PreviewPidPath()));
    } else {
        rc = RunManager();
    }
    CoUninitialize();
    return rc;
}
