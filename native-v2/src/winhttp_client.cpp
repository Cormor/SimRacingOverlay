#include "winhttp_client.h"
#include "common.h"
#include "win_sync.h"

#include <bcrypt.h>
#include <shlwapi.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shlwapi.lib")

namespace sro {

namespace {

// Zero-copy WinHttpCrackUrl (no fixed stack buffers; handles 4KB+ GitHub SAS JWT query strings safely)
bool CrackHttpsUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port, std::wstring& pathAndQuery) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = 1;
    uc.dwUrlPathLength = 1;
    uc.dwExtraInfoLength = 1;
    uc.dwUserNameLength = 1;
    uc.dwPasswordLength = 1;
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return false;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
    if (uc.dwUserNameLength != 0 || uc.dwPasswordLength != 0) return false;
    if (uc.nPort != 0 && uc.nPort != INTERNET_DEFAULT_HTTPS_PORT) return false;
    std::wstring extra = (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0)
        ? std::wstring(uc.lpszExtraInfo, uc.dwExtraInfoLength) : std::wstring();
    if (extra.find(L'#') != std::wstring::npos) return false;
    if (!uc.lpszHostName || uc.dwHostNameLength == 0) return false;
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    port = uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT;
    pathAndQuery = (uc.lpszUrlPath && uc.dwUrlPathLength > 0)
        ? std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength) : std::wstring(L"/");
    pathAndQuery += extra;
    return true;
}

std::wstring ResolveRedirectUrl(const std::wstring& baseUrl, const std::wstring& location) {
    if (location.empty()) return {};
    // Preserve exact percent-encoding (e.g. GitHub SAS JWT query parameters) with flags=0
    DWORD needed = static_cast<DWORD>(baseUrl.size() + location.size() + 64);
    std::wstring combined(needed, L'\0');
    HRESULT hr = UrlCombineW(baseUrl.c_str(), location.c_str(), combined.data(), &needed, 0);
    if (hr == E_POINTER && needed > 0 && needed < 16384) {
        combined.assign(needed + 1, L'\0');
        hr = UrlCombineW(baseUrl.c_str(), location.c_str(), combined.data(), &needed, 0);
    }
    if (FAILED(hr)) return {};
    combined.resize(needed);
    return combined;
}

bool ParseStrictUInt64(const std::wstring& s, uint64_t& out) {
    if (s.empty() || s.size() > 20) return false;
    uint64_t v = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return false;
        uint64_t d = static_cast<uint64_t>(c - L'0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    out = v;
    return true;
}

}  // namespace

HttpDownloadResult HttpDownloadHttps(const std::wstring& startUrl, const HttpDownloadOptions& opts) {
    HttpDownloadResult res;
    const DWORD idleMs = std::max<DWORD>(5000, opts.timeoutMs);
    auto isCancelled = [&]() -> bool {
        return opts.cancelEvent && WaitForSingleObject(opts.cancelEvent, 0) == WAIT_OBJECT_0;
    };

    HINTERNET hSession = WinHttpOpen(opts.userAgent.c_str(),
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        res.error = "无法初始化网络会话";
        return res;
    }
    const int reqTimeout = static_cast<int>(std::min<DWORD>(idleMs, 60000));
    WinHttpSetTimeouts(hSession, reqTimeout, reqTimeout, reqTimeout, reqTimeout);

    std::wstring currentUrl = startUrl;
    for (int hop = 0; hop <= opts.maxRedirects; ++hop) {
        if (isCancelled()) {
            res.error = "下载已取消";
            WinHttpCloseHandle(hSession);
            return res;
        }

        std::string allowErr;
        if (opts.allowUrl && !opts.allowUrl(currentUrl, hop, allowErr)) {
            res.error = allowErr.empty() ? "下载地址不受信任" : allowErr;
            WinHttpCloseHandle(hSession);
            return res;
        }

        std::wstring host, pathAndQuery;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!CrackHttpsUrl(currentUrl, host, port, pathAndQuery)) {
            res.error = "下载地址无效（仅允许 HTTPS）";
            WinHttpCloseHandle(hSession);
            return res;
        }

        HINTERNET hConn = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConn) {
            res.error = "无法连接服务器";
            WinHttpCloseHandle(hSession);
            return res;
        }
        HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", pathAndQuery.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hReq) {
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            res.error = "无法创建网络请求";
            return res;
        }

        DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        DWORD disableCookies = WINHTTP_DISABLE_COOKIES;
        if (!WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy)) ||
            !WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disableCookies, sizeof(disableCookies))) {
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            res.error = "无法配置安全请求策略";
            return res;
        }

        std::wstring headers = L"Accept: " + opts.accept + L"\r\nAccept-Encoding: identity\r\n";
        BOOL sent = WinHttpSendRequest(hReq, headers.c_str(), static_cast<DWORD>(headers.size()),
                                       WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        BOOL recvd = sent && WinHttpReceiveResponse(hReq, nullptr);
        if (!recvd) {
            DWORD err = GetLastError();
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSession);
            res.error = (err == ERROR_WINHTTP_TIMEOUT) ? "下载超时，请重试" : "网络连接失败，请稍后重试";
            return res;
        }

        DWORD status = 0, ssz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz, WINHTTP_NO_HEADER_INDEX);
        res.statusCode = static_cast<int>(status);

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (hop >= opts.maxRedirects) {
                WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession);
                res.error = "重定向次数过多";
                return res;
            }
            DWORD locSize = 0;
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                WINHTTP_NO_OUTPUT_BUFFER, &locSize, WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || locSize == 0 || locSize > 16384) {
                WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession);
                res.error = "重定向缺少目标地址";
                return res;
            }
            std::wstring loc(locSize / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                     loc.data(), &locSize, WINHTTP_NO_HEADER_INDEX)) {
                WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession);
                res.error = "重定向读取失败";
                return res;
            }
            loc.resize(locSize / sizeof(wchar_t));
            while (!loc.empty() && loc.back() == L'\0') loc.pop_back();
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConn);
            currentUrl = ResolveRedirectUrl(currentUrl, loc);
            if (currentUrl.empty()) {
                WinHttpCloseHandle(hSession);
                res.error = "重定向地址无效";
                return res;
            }
            continue;
        }

        if (status != 200) {
            WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession);
            res.error = "下载失败（HTTP " + std::to_string(status) + "）";
            return res;
        }

        int64_t declaredLen = -1;
        wchar_t clBuf[64]{};
        DWORD clSize = sizeof(clBuf);
        if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
            std::wstring clStr(clBuf, clSize / sizeof(wchar_t));
            while (!clStr.empty() && clStr.back() == L'\0') clStr.pop_back();
            uint64_t v = 0;
            if (!ParseStrictUInt64(clStr, v) || v > opts.maxBytes) {
                WinHttpCloseHandle(hReq); WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession);
                res.error = "文件大小超出允许范围";
                return res;
            }
            declaredLen = static_cast<int64_t>(v);
        }

        BCRYPT_ALG_HANDLE hAlg = nullptr;
        BCRYPT_HASH_HANDLE hHash = nullptr;
        bool hashOk = (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
                       BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0);
        HANDLE outFile = INVALID_HANDLE_VALUE;
        if (!opts.saveToFile.empty()) {
            if (!EnsureParentDir(opts.saveToFile)) {
                res.error = "无法创建下载目标文件";
                hashOk = false;
            } else {
                outFile = CreateFileW(opts.saveToFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (outFile == INVALID_HANDLE_VALUE) {
                    res.error = "无法写入下载目标文件";
                    hashOk = false;
                }
            }
        }

        bool readOk = hashOk;
        // Watch cancelEvent while reading so exit/dispose aborts a stalled WinHttpReadData immediately
        std::atomic<bool> reqClosed{false};
        HANDLE doneWatchEv = nullptr;
        HANDLE watchThread = nullptr;
        if (readOk && opts.cancelEvent) {
            doneWatchEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (doneWatchEv) {
                HANDLE cancelEv = opts.cancelEvent;
                watchThread = StartWinThread([doneWatchEv, cancelEv, hReq, &reqClosed]() {
                    HANDLE ws[2] = {doneWatchEv, cancelEv};
                    if (WaitForMultipleObjects(2, ws, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
                        if (!reqClosed.exchange(true)) WinHttpCloseHandle(hReq);
                    }
                });
            }
        }

        std::vector<uint8_t> buf(65536);
        size_t received = 0;
        double lastProgressAt = NowMonotonicMs();
        while (readOk) {
            if (isCancelled()) {
                res.error = "下载已取消";
                readOk = false;
                break;
            }
            DWORD got = 0;
            if (!WinHttpReadData(hReq, buf.data(), static_cast<DWORD>(buf.size()), &got)) {
                DWORD err = GetLastError();
                res.error = isCancelled() ? "下载已取消"
                          : (err == ERROR_WINHTTP_TIMEOUT) ? "下载无响应超时，请重试" : "下载中断";
                readOk = false;
                break;
            }
            if (got == 0) break;
            lastProgressAt = NowMonotonicMs();
            received += got;
            if (received > opts.maxBytes) {
                res.error = "文件大小超出允许范围";
                readOk = false;
                break;
            }
            if (BCryptHashData(hHash, buf.data(), got, 0) != 0) {
                res.error = "校验计算失败";
                readOk = false;
                break;
            }
            if (outFile != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                if (!WriteFile(outFile, buf.data(), got, &written, nullptr) || written != got) {
                    res.error = "写入下载文件失败";
                    readOk = false;
                    break;
                }
            } else {
                res.bytes.insert(res.bytes.end(), buf.data(), buf.data() + got);
            }
            if (opts.onProgress) opts.onProgress(received, declaredLen);
            if (NowMonotonicMs() - lastProgressAt > static_cast<double>(idleMs)) {
                res.error = "下载无响应超时，请重试";
                readOk = false;
                break;
            }
        }
        if (doneWatchEv) SetEvent(doneWatchEv);
        if (watchThread) {
            WaitForSingleObject(watchThread, 2000);
            CloseHandle(watchThread);
        }
        if (doneWatchEv) CloseHandle(doneWatchEv);

        if (readOk && declaredLen >= 0 && static_cast<int64_t>(received) != declaredLen) {
            res.error = "下载内容不完整";
            readOk = false;
        }
        if (outFile != INVALID_HANDLE_VALUE) {
            if (readOk) FlushFileBuffers(outFile);
            CloseHandle(outFile);
            if (!readOk) DeleteFileW(opts.saveToFile.c_str());
        }
        if (hHash) {
            if (readOk) {
                uint8_t digest[32]{};
                if (BCryptFinishHash(hHash, digest, 32, 0) == 0) {
                    res.sha256Hex = BytesToHexLower(digest, 32);
                } else {
                    readOk = false;
                    res.error = "校验计算失败";
                }
            }
            BCryptDestroyHash(hHash);
        }
        if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
        if (!reqClosed.exchange(true)) WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);

        if (readOk) {
            res.ok = true;
            res.totalBytes = received;
        } else {
            res.bytes.clear();
        }
        return res;
    }

    WinHttpCloseHandle(hSession);
    res.error = "重定向次数过多";
    return res;
}

bool HttpGetLocal(int port, const std::wstring& path, std::string& outBody, DWORD timeoutMs) {
    outBody.clear();
    HINTERNET hSession = WinHttpOpen(L"SimRacingOverlay-Local/1.9",
                                     WINHTTP_ACCESS_TYPE_NO_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET hConn = WinHttpConnect(hSession, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0);
    if (!hConn) { WinHttpCloseHandle(hSession); return false; }
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession); return false; }
    bool ok = false;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0, ssz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buf[8192];
            DWORD got = 0;
            ok = true;
            while (true) {
                if (!WinHttpReadData(hReq, buf, sizeof(buf), &got)) { ok = false; break; }
                if (got == 0) break;
                if (outBody.size() + got > 2u * 1024u * 1024u) { ok = false; break; }
                outBody.append(buf, got);
            }
        }
    }
    if (!ok) outBody.clear();
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);
    return ok;
}

}  // namespace sro
