#pragma once
// Windows SDK 的 EventToken.h 最小替代（WebView2.h 只需要这个结构体）
struct EventRegistrationToken {
    __int64 value;
};
