#pragma once
#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace sro {

struct HttpDownloadOptions {
    std::wstring userAgent = L"SimRacingOverlay/1.9";
    std::wstring accept = L"application/octet-stream";
    size_t maxBytes = 12u * 1024u * 1024u;
    int maxRedirects = 4;
    DWORD timeoutMs = 30000;  // Idle / stall timeout per connect/send/read (not a total wall-clock cap)
    HANDLE cancelEvent = nullptr;  // Optional event; when signaled, aborts in-flight download cleanly
    std::wstring saveToFile;  // If non-empty, stream directly to file instead of memory
    std::function<bool(const std::wstring& url, int hop, std::string& err)> allowUrl;
    std::function<void(size_t received, int64_t total)> onProgress;
};

struct HttpDownloadResult {
    bool ok = false;
    int statusCode = 0;
    std::vector<uint8_t> bytes;
    std::string sha256Hex;
    size_t totalBytes = 0;
    std::string error;
};

// Manual per-hop HTTPS downloader via WinHTTP with system auto-proxy.
// Enforces HTTPS-only, per-hop URL allowlist, max redirects, idle/stall timeout, and byte limits.
HttpDownloadResult HttpDownloadHttps(const std::wstring& startUrl, const HttpDownloadOptions& opts);

// Simple local HTTP GET to 127.0.0.1 (no proxy, short timeout).
bool HttpGetLocal(int port, const std::wstring& path, std::string& outBody, DWORD timeoutMs = 1200);

}  // namespace sro
