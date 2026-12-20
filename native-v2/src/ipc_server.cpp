#include <winsock2.h>
#include <ws2tcpip.h>
#include "ipc_server.h"
#include "common.h"
#include "win_sync.h"

#include <algorithm>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")

namespace sro {

namespace {

bool ParseStrictSize(const std::string& v, size_t& out) {
    if (v.empty() || v.size() > 12) return false;
    size_t val = 0;
    for (char c : v) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + static_cast<size_t>(c - '0');
    }
    out = val;
    return true;
}

bool RecvExact(SOCKET s, char* buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        int r = recv(s, buf + got, static_cast<int>(std::min<size_t>(len - got, 65536)), 0);
        if (r <= 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

void SendHttpResponse(SOCKET s, const char* status, const char* contentType,
                      const std::string& body, const std::string& allowOrigin) {
    std::string hdr = std::string("HTTP/1.1 ") + status +
                      "\r\nContent-Type: " + contentType +
                      "\r\nCache-Control: no-store" +
                      "\r\nAccess-Control-Allow-Origin: " + allowOrigin +
                      "\r\nAccess-Control-Allow-Headers: Content-Type, X-Host-Token" +
                      "\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS" +
                      "\r\nAccess-Control-Max-Age: 86400" +
                      "\r\nContent-Length: " + std::to_string(body.size()) +
                      "\r\nConnection: close\r\n\r\n";
    send(s, hdr.data(), static_cast<int>(hdr.size()), 0);
    if (!body.empty()) {
        size_t off = 0;
        while (off < body.size()) {
            int n = send(s, body.data() + off, static_cast<int>(std::min<size_t>(body.size() - off, 65536)), 0);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
    }
}

}  // namespace

LocalIpcServer::~LocalIpcServer() {
    stop();
}

bool LocalIpcServer::start(int bridgePort, const std::string& hudToken, const std::string& mgrToken, bool testMode,
                           LayoutSaveFn onSaveLayout, VrFrameFn onVrFrame, MgrIpcFn onMgrIpc, TestDiagFn onTestDiag) {
    stop();
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    wsaStarted_ = true;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 32) != 0) {
        closesocket(s);
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }

    int len = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        closesocket(s);
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }

    auto st = std::make_shared<State>();
    st->listenSock = static_cast<uintptr_t>(s);
    st->port = ntohs(addr.sin_port);
    st->bridgePort = bridgePort;
    st->hudToken = hudToken;
    st->mgrToken = mgrToken;
    st->testMode = testMode;
    st->onSaveLayout = std::move(onSaveLayout);
    st->onVrFrame = std::move(onVrFrame);
    st->onMgrIpc = std::move(onMgrIpc);
    st->onTestDiag = std::move(onTestDiag);
    st->running = true;

    state_ = st;
    threadHandle_ = StartWinThread([st] { acceptLoop(st); });
    if (!threadHandle_) {
        st->running = false;
        closesocket(s);
        st->listenSock = ~static_cast<uintptr_t>(0);
        state_.reset();
        WSACleanup();
        wsaStarted_ = false;
        return false;
    }
    return true;
}

void LocalIpcServer::stop() {
    auto st = state_;
    if (st) {
        st->running = false;
        if (st->listenSock != ~static_cast<uintptr_t>(0)) {
            closesocket(static_cast<SOCKET>(st->listenSock));
            st->listenSock = ~static_cast<uintptr_t>(0);
        }
    }
    if (threadHandle_) {
        WaitForSingleObject(threadHandle_, 3000);
        CloseHandle(threadHandle_);
        threadHandle_ = nullptr;
    }
    if (st) {
        {
            WinGuard lk(st->clientsMu);
            for (uintptr_t sv : st->activeSocks) {
                shutdown(static_cast<SOCKET>(sv), SD_BOTH);
            }
        }
        double deadline = NowMonotonicMs() + 2000.0;
        while (st->activeClients.load() > 0 && NowMonotonicMs() < deadline) Sleep(10);
        state_.reset();
    }
    if (wsaStarted_) {
        WSACleanup();
        wsaStarted_ = false;
    }
}

void LocalIpcServer::acceptLoop(std::shared_ptr<State> st) {
    while (st->running) {
        SOCKET ls = static_cast<SOCKET>(st->listenSock);
        if (ls == INVALID_SOCKET) break;
        SOCKET client = accept(ls, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            if (!st->running) break;
            Sleep(10);
            continue;
        }
        if (st->activeClients.load() >= 64) {
            closesocket(client);
            continue;
        }
        ++st->activeClients;
        uintptr_t sockVal = static_cast<uintptr_t>(client);
        {
            WinGuard lk(st->clientsMu);
            st->activeSocks.insert(sockVal);
        }
        bool spawned = SpawnDetachedThread([st, sockVal] {
            handleClient(st, sockVal);
            {
                WinGuard lk(st->clientsMu);
                st->activeSocks.erase(sockVal);
            }
            --st->activeClients;
        });
        if (!spawned) {
            {
                WinGuard lk(st->clientsMu);
                st->activeSocks.erase(sockVal);
            }
            --st->activeClients;
            closesocket(client);
        }
    }
}

void LocalIpcServer::handleClient(const std::shared_ptr<State>& st, uintptr_t sockVal) {
    SOCKET s = static_cast<SOCKET>(sockVal);
    DWORD rcvTimeout = 5000;
    DWORD sndTimeout = 10000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeout), sizeof(sndTimeout));
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    std::string allowOrigin = "http://127.0.0.1:" + std::to_string(st->bridgePort);
    std::string headerBuf;
    headerBuf.reserve(2048);
    char ch = 0;
    while (headerBuf.size() < 16384) {
        int r = recv(s, &ch, 1, 0);
        if (r <= 0) { closesocket(s); return; }
        headerBuf.push_back(ch);
        if (headerBuf.size() >= 4 &&
            headerBuf.compare(headerBuf.size() - 4, 4, "\r\n\r\n") == 0) {
            break;
        }
    }
    if (headerBuf.size() < 16 || headerBuf.compare(headerBuf.size() - 4, 4, "\r\n\r\n") != 0) {
        closesocket(s);
        return;
    }

    size_t firstEnd = headerBuf.find("\r\n");
    std::string reqLine = headerBuf.substr(0, firstEnd);
    size_t sp1 = reqLine.find(' ');
    size_t sp2 = sp1 == std::string::npos ? std::string::npos : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) { closesocket(s); return; }
    std::string method = reqLine.substr(0, sp1);
    std::string fullPath = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);

    std::string path = fullPath;
    std::string query;
    size_t qpos = fullPath.find('?');
    if (qpos != std::string::npos) {
        path = fullPath.substr(0, qpos);
        query = fullPath.substr(qpos + 1);
    }

    // Parse headers
    std::string reqToken;
    std::string origin;
    size_t contentLength = 0;
    bool badLength = false;
    bool hasChunked = false;
    size_t pos = firstEnd + 2;
    while (pos < headerBuf.size() - 2) {
        size_t eol = headerBuf.find("\r\n", pos);
        if (eol == std::string::npos || eol == pos) break;
        std::string line = headerBuf.substr(pos, eol - pos);
        pos = eol + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string k = ToLowerAscii(line.substr(0, colon));
        std::string v = line.substr(colon + 1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
        if (k == "x-host-token") reqToken = v;
        else if (k == "origin") origin = v;
        else if (k == "transfer-encoding") {
            if (ToLowerAscii(v).find("chunked") != std::string::npos) hasChunked = true;
        } else if (k == "content-length") {
            if (!ParseStrictSize(v, contentLength)) badLength = true;
        }
    }

    if (method == "OPTIONS") {
        std::string corsOrigin = (origin == ("http://localhost:" + std::to_string(st->bridgePort))) ? origin : allowOrigin;
        SendHttpResponse(s, "204 No Content", "text/plain", "", corsOrigin);
        closesocket(s);
        return;
    }

    std::string localhostOrigin = "http://localhost:" + std::to_string(st->bridgePort);
    std::string corsOrigin = (origin == localhostOrigin) ? localhostOrigin : allowOrigin;
    bool originOk = origin.empty() || origin == allowOrigin || origin == localhostOrigin;
    bool isHudToken = (!st->hudToken.empty() && reqToken == st->hudToken);
    bool isMgrToken = (!st->mgrToken.empty() && reqToken == st->mgrToken);
    if (!originOk || (!isHudToken && !isMgrToken)) {
        SendHttpResponse(s, "403 Forbidden", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"forbidden\"}", corsOrigin);
        closesocket(s);
        return;
    }
    if (hasChunked || badLength) {
        SendHttpResponse(s, "400 Bad Request", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"invalid length\"}", corsOrigin);
        closesocket(s);
        return;
    }

    if (method == "POST" && path == "/sync/layout-save") {
        if (!isMgrToken) {
            SendHttpResponse(s, "403 Forbidden", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"manager token required\"}", corsOrigin);
            closesocket(s);
            return;
        }
        if (contentLength == 0 || contentLength > 4u * 1024u * 1024u) {
            SendHttpResponse(s, "413 Payload Too Large", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"invalid size\"}", corsOrigin);
            closesocket(s);
            return;
        }
        std::string body(contentLength, '\0');
        if (!RecvExact(s, body.data(), contentLength)) { closesocket(s); return; }
        Json input;
        if (!JsonParser::parse(body, input)) {
            SendHttpResponse(s, "400 Bad Request", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"invalid json\"}", corsOrigin);
            closesocket(s);
            return;
        }
        Json resp = (st->running && st->onSaveLayout) ? st->onSaveLayout(input) : Json::object();
        SendHttpResponse(s, "200 OK", "application/json; charset=utf-8", resp.dump(), corsOrigin);
    } else if (method == "POST" && path == "/ipc") {
        if (!isMgrToken) {
            SendHttpResponse(s, "403 Forbidden", "application/json; charset=utf-8", "{\"rejected\":true,\"error\":\"manager token required\"}", corsOrigin);
            closesocket(s);
            return;
        }
        if (contentLength == 0 || contentLength > 16u * 1024u * 1024u) {
            SendHttpResponse(s, "413 Payload Too Large", "application/json; charset=utf-8", "{\"rejected\":true,\"error\":\"invalid size\"}", corsOrigin);
            closesocket(s);
            return;
        }
        std::string body(contentLength, '\0');
        if (!RecvExact(s, body.data(), contentLength)) { closesocket(s); return; }
        Json input;
        if (!JsonParser::parse(body, input) || !input.isObject()) {
            SendHttpResponse(s, "400 Bad Request", "application/json; charset=utf-8", "{\"rejected\":true,\"error\":\"invalid json\"}", corsOrigin);
            closesocket(s);
            return;
        }
        Json resp = (st->running && st->onMgrIpc) ? st->onMgrIpc(input) : Json::object();
        SendHttpResponse(s, "200 OK", "application/json; charset=utf-8", resp.dump(), corsOrigin);
    } else if (method == "POST" && path == "/vr-frame") {
        if (!isHudToken) {
            SendHttpResponse(s, "403 Forbidden", "application/json; charset=utf-8", "{\"ok\":false}", corsOrigin);
            closesocket(s);
            return;
        }
        constexpr size_t kVrBytes = 640u * 640u * 4u;
        if (contentLength != 0 && contentLength != kVrBytes) {
            SendHttpResponse(s, "400 Bad Request", "application/json; charset=utf-8", "{\"ok\":false}", corsOrigin);
            closesocket(s);
            return;
        }
        int epoch = -1;
        size_t ep = query.find("epoch=");
        if (ep != std::string::npos && (ep == 0 || query[ep - 1] == '&')) {
            size_t vs = ep + 6;
            size_t ve = query.find('&', vs);
            std::string val = query.substr(vs, ve == std::string::npos ? std::string::npos : ve - vs);
            if (!val.empty() && val.size() <= 9) {
                bool okDigits = true;
                int parsed = 0;
                for (char c : val) {
                    if (c < '0' || c > '9') { okDigits = false; break; }
                    parsed = parsed * 10 + (c - '0');
                }
                if (okDigits) epoch = parsed;
            }
        }
        if (epoch < 0) {
            SendHttpResponse(s, "400 Bad Request", "application/json; charset=utf-8", "false", corsOrigin);
            closesocket(s);
            return;
        }
        std::vector<uint8_t> pixels(contentLength);
        if (contentLength > 0 && !RecvExact(s, reinterpret_cast<char*>(pixels.data()), contentLength)) {
            closesocket(s);
            return;
        }
        bool ok = (st->running && st->onVrFrame) ? st->onVrFrame(epoch, contentLength ? pixels.data() : nullptr, contentLength) : false;
        SendHttpResponse(s, "200 OK", "application/json; charset=utf-8", ok ? "true" : "false", corsOrigin);
    } else if (st->testMode && method == "GET" && path == "/test/diag") {
        Json resp = (st->running && st->onTestDiag) ? st->onTestDiag(query) : Json::object();
        SendHttpResponse(s, "200 OK", "application/json; charset=utf-8", resp.dump(), corsOrigin);
    } else {
        SendHttpResponse(s, "404 Not Found", "application/json; charset=utf-8", "{\"ok\":false}", corsOrigin);
    }

    closesocket(s);
}

}  // namespace sro
