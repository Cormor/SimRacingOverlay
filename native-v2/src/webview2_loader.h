#pragma once
#include <windows.h>
#include <objidl.h>
#include <unknwn.h>

// Official Microsoft.Web.WebView2 SDK header & static loader (WebView2LoaderStatic.lib).
#include "WebView2.h"

namespace sro {

inline HRESULT CreateSystemWebView2Environment(
    LPCWSTR userDataFolder,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* handler) {
    SetEnvironmentVariableW(
        L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
        L"--disable-background-timer-throttling --disable-renderer-backgrounding --disable-backgrounding-occluded-windows");
    SetEnvironmentVariableW(L"WEBVIEW2_DEFAULT_BACKGROUND_COLOR", L"0x00000000");
    return CreateCoreWebView2EnvironmentWithOptions(nullptr, userDataFolder, nullptr, handler);
}

}  // namespace sro
