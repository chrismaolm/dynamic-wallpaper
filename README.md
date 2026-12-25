# dynamic-wallpaper

Windows 桌面动态壁纸工具（C++ 原生版）。把 HTML（展现动态网页效果）、图片、视频设为桌面壁纸，也可设为锁屏壁纸；自带管理器界面，预览、切换、一键应用。
<img width="3945" height="864" alt="image" src="https://github.com/user-attachments/assets/f9fe5a60-20be-4c53-8677-01db40e5d136" />

## 特点

- 原生 C++ 程序，解压双击可跑，不需要 Python
- 基于 WebView2 渲染 HTML 壁纸（系统需有 WebView2 Runtime，Win11 自带）
- 管理器：壁纸列表、预览、应用到桌面 / 锁屏
- 示例壁纸在 `wallpapers/`：星空粒子、渐变流光、极简时钟（HTML）

## 使用

见 [使用说明.md](使用说明.md)。成品包包含 `wallpaper.exe` 与 `WebView2Loader.dll`（二进制文件不在本仓库内）。

## 编译

`build.sh` 为 Linux 下用 llvm-mingw 交叉编译的脚本，依赖 WebView2 SDK 头文件与 `WebView2Loader` 导入库（不在本仓库内，需自行准备 `sdk/` 与 `lib/` 目录后调整路径）。

源码在 `src/`：`main.cpp` 入口、`manager.cpp` 管理器界面、`engine.cpp` 壁纸引擎、`preview.cpp` 预览、`webview_host.h` WebView2 宿主。
