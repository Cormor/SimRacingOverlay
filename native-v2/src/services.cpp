#include "services.h"
#include "common.h"
#include "winhttp_client.h"

#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace sro {

namespace {

constexpr size_t kWheelMaxBytes = 8u * 1024u * 1024u;
constexpr size_t kJsonPackMaxBytes = 12u * 1024u * 1024u;
constexpr size_t kManifestMaxBytes = 256u * 1024u;
constexpr size_t kSetupMaxBytes = 768u * 1024u * 1024u;
constexpr const char* kExpectedCertSha256 = "18433d307b60c6962508c20e35e36206851bf69e2683a24fa43b2ec689ae69ca";
constexpr const char* kRepo = "Cormor/SimRacingOverlay";
constexpr const char* kWheelPrefix = "/Cormor/SimRacingOverlay/releases/download/";

const std::vector<std::string>& AlgorithmFileNames() {
    static const std::vector<std::string> kAlgos = {
        "telemetry-context.js", "handling.js", "legacy-chassis-response.js", "chassis-response.js",
        "suspension-contact.js", "realtime-response.js", "feedback-research.js",
        "pedal-traction.js", "assist.js", "g-ball.js"
    };
    return kAlgos;
}

bool IsLowerHex32(const std::string& s) {
    if (s.size() != 32) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool IsLowerHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

bool IsSafeWheelId(const std::string& s) {
    if (s.empty() || s.size() > 64 || s == "default") return false;
    if (!(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

bool IsSafeCompId(const std::string& s) {
    if (s.empty() || s.size() > 80) return false;
    if (!(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) return false;
    }
    return true;
}

bool IsSafeJsFile(const std::string& s) {
    if (s.size() < 4 || s.size() > 103) return false;
    if (s.compare(s.size() - 3, 3, ".js") != 0) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= '0' && s[0] <= '9'))) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

bool IsReservedWinName(const std::string& s) {
    std::string base = ToLowerAscii(s);
    size_t dot = base.find('.');
    if (dot != std::string::npos) base.resize(dot);
    if (base == "con" || base == "prn" || base == "aux" || base == "nul") return true;
    if (base.size() == 4 && (base.rfind("com", 0) == 0 || base.rfind("lpt", 0) == 0) &&
        base[3] >= '1' && base[3] <= '9') return true;
    return false;
}

bool IsValidArtifactName(const std::string& s) {
    if (s.empty() || s.size() > 160 || s.back() == '.') return false;
    if (IsReservedWinName(s)) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= '0' && s[0] <= '9'))) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}

bool DecodeBase64Strict(const std::string& in, std::vector<uint8_t>& out) {
    if (in.empty() || (in.size() % 4) != 0) return false;
    static const int8_t kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    out.clear();
    out.reserve((in.size() / 4) * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        int a = kDec[static_cast<uint8_t>(in[i])];
        int b = kDec[static_cast<uint8_t>(in[i + 1])];
        int c = kDec[static_cast<uint8_t>(in[i + 2])];
        int d = kDec[static_cast<uint8_t>(in[i + 3])];
        if (a < 0 || b < 0 || c == -1 || d == -1) return false;
        if (c == -2 && d != -2) return false;
        if ((c == -2 || d == -2) && i + 4 != in.size()) return false;
        if (c == -2 && (b & 0xF) != 0) return false;
        if (c != -2 && d == -2 && (c & 0x3) != 0) return false;
        out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
        if (c != -2) out.push_back(static_cast<uint8_t>(((b & 0xF) << 4) | (c >> 2)));
        if (d != -2) out.push_back(static_cast<uint8_t>(((c & 0x3) << 6) | d));
    }
    return true;
}

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

// Zero-copy WinHttpCrackUrl so 4KB+ GitHub SAS JWT query parameters never fail with ERROR_INSUFFICIENT_BUFFER
bool ParseHttpsHostAndPath(const std::wstring& url, std::string& hostLower, std::string& pathUtf8, std::string& extraUtf8) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    uc.dwUserNameLength = static_cast<DWORD>(-1);
    uc.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return false;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
    if (uc.nPort != 0 && uc.nPort != INTERNET_DEFAULT_HTTPS_PORT) return false;
    if (uc.dwUserNameLength > 0 || uc.dwPasswordLength > 0) return false;
    std::wstring extraW = (uc.lpszExtraInfo && uc.dwExtraInfoLength) ? std::wstring(uc.lpszExtraInfo, uc.dwExtraInfoLength) : std::wstring();
    if (extraW.find(L'#') != std::wstring::npos) return false;
    if (!uc.lpszHostName || uc.dwHostNameLength == 0) return false;
    hostLower = ToLowerAscii(WideToUtf8(std::wstring(uc.lpszHostName, uc.dwHostNameLength)));
    pathUtf8 = (uc.lpszUrlPath && uc.dwUrlPathLength) ? WideToUtf8(std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength)) : std::string();
    extraUtf8 = WideToUtf8(extraW);
    return true;
}

bool AllowedWheelUrl(const std::wstring& url, int hop, std::string& err) {
    std::string host, path, extra;
    if (!ParseHttpsHostAndPath(url, host, path, extra)) { err = "盘面下载地址不受信任"; return false; }
    if (host == "github.com" && path.rfind(kWheelPrefix, 0) == 0 && path.size() > std::strlen(kWheelPrefix) && extra.empty()) {
        return true;
    }
    if (hop > 0 && (host == "release-assets.githubusercontent.com" || host == "objects.githubusercontent.com")) {
        return true;
    }
    err = "盘面下载地址不受信任";
    return false;
}

bool AllowedUpdateUrl(const std::wstring& url, int hop, std::string& err) {
    std::string host, path, extra;
    if (!ParseHttpsHostAndPath(url, host, path, extra)) { err = "下载地址不属于配置的 GitHub Release"; return false; }
    const std::string apiPath = std::string("/repos/") + kRepo + "/releases/latest";
    const std::string assetPrefix = std::string("/repos/") + kRepo + "/releases/assets/";
    if (host == "api.github.com" && extra.empty()) {
        if (path == apiPath) return true;
        if (path.rfind(assetPrefix, 0) == 0 && path.size() > assetPrefix.size()) {
            std::string idPart = path.substr(assetPrefix.size());
            if (idPart[0] != '0') {
                bool digits = true;
                for (char c : idPart) {
                    if (c < '0' || c > '9') { digits = false; break; }
                }
                if (digits) return true;
            }
        }
    }
    if (hop > 0 && (host == "release-assets.githubusercontent.com" || host == "objects.githubusercontent.com")) {
        return true;
    }
    err = "下载地址不属于配置的 GitHub Release";
    return false;
}

bool EndsWithAsciiCI(const std::string& s, const char* suffix) {
    size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    std::string tail = ToLowerAscii(s.substr(s.size() - slen));
    return tail == suffix;
}

bool EndsWithWideCI(const std::wstring& s, const wchar_t* suffix) {
    size_t slen = wcslen(suffix);
    if (s.size() < slen) return false;
    std::wstring tail = ToLowerWide(s.substr(s.size() - slen));
    return tail == suffix;
}

std::string UrlEncodeComponent(const std::string& s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

bool Utf8CodePointCount(const std::string& s, size_t& outCount) {
    outCount = 0;
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= n) return false;
            uint8_t c1 = static_cast<uint8_t>(s[i + 1]);
            if ((c1 & 0xC0) != 0x80 || c < 0xC2) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= n) return false;
            uint8_t c1 = static_cast<uint8_t>(s[i + 1]);
            uint8_t c2 = static_cast<uint8_t>(s[i + 2]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;  // UTF-16 surrogates
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= n) return false;
            uint8_t c1 = static_cast<uint8_t>(s[i + 1]);
            uint8_t c2 = static_cast<uint8_t>(s[i + 2]);
            uint8_t c3 = static_cast<uint8_t>(s[i + 3]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c > 0xF4 || (c == 0xF4 && c1 >= 0x90)) return false;
            i += 4;
        } else {
            return false;
        }
        ++outCount;
    }
    return true;
}

bool ValidateBasicJsSyntax(const std::string& code, std::string& err) {
    // Only reject empty, NUL-containing, or invalid UTF-8 payloads.
    // Real syntax & runtime validation is performed by WebView2's V8 engine with automatic rollback on failure,
    // avoiding hand-rolled lexer false positives on modern JS regex literals such as `/['"]/g` or `/\(/g`.
    if (code.empty() || code.find('\0') != std::string::npos || !JsonParser::isValidUtf8(code)) {
        err = "脚本编码无效或为空";
        return false;
    }
    for (unsigned char c : code) {
        if (c > 0x20) return true;
    }
    err = "脚本内容为空";
    return false;
}

void RemoveDirRecursiveBestEffort(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirRecursiveBestEffort(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

void CleanupOldUpdatePkgs(const std::wstring& dataRoot) {
    if (dataRoot.empty()) return;
    std::wstring updatesDir = dataRoot + L"\\runtime\\updates";
    if (!IsPlainPathNoReparse(updatesDir) || !DirExists(updatesDir)) return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((updatesDir + L"\\pkg-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        RemoveDirRecursiveBestEffort(updatesDir + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

}  // namespace

// ============================================================================
// 1. WheelStore
// ============================================================================

bool WheelStore::ValidateWheelPngBase64(const std::string& dataUrl, std::string& err) {
    static constexpr const char* kPrefix = "data:image/png;base64,";
    if (dataUrl.rfind(kPrefix, 0) != 0) { err = "盘面图片必须是 PNG"; return false; }
    std::string enc = dataUrl.substr(std::strlen(kPrefix));
    if (enc.empty() || enc.size() > kWheelMaxBytes) { err = "盘面 PNG 编码无效"; return false; }
    std::vector<uint8_t> bytes;
    if (!DecodeBase64Strict(enc, bytes)) { err = "盘面 PNG 编码无效"; return false; }
    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (bytes.size() < 33 || std::memcmp(bytes.data(), kSig, 8) != 0 ||
        ReadBE32(bytes.data() + 8) != 13 || std::memcmp(bytes.data() + 12, "IHDR", 4) != 0 ||
        ReadBE32(bytes.data() + 16) != 1315 || ReadBE32(bytes.data() + 20) != 1197) {
        err = "盘面 PNG 尺寸或文件头无效";
        return false;
    }
    return true;
}

bool WheelStore::ValidateWheelPack(const Json& data, std::string& err) {
    auto finiteRange = [](const Json& v, double lo, double hi) {
        return v.isNumber() && std::isfinite(v.n) && v.n >= lo && v.n <= hi;
    };
    auto intRange = [](const Json& v, int lo, int hi) {
        return v.isNumber() && std::isfinite(v.n) && std::floor(v.n) == v.n && v.n >= lo && v.n <= hi;
    };
    auto isValidCtrlId = [](const std::string& s) {
        if (s.empty() || s.size() > 64 || !(s[0] >= 'a' && s[0] <= 'z')) return false;
        for (char c : s) {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
        }
        return true;
    };

    if (!data.isObject() || data.get("schemaVersion").asInt(0) != 1 || !IsSafeWheelId(data.get("id").asStr())) {
        err = "盘面格式或标识无效";
        return false;
    }
    if (!data.get("name").isString()) { err = "盘面名称无效"; return false; }
    std::string name = data.get("name").asStr();
    size_t nameChars = 0;
    if (!Utf8CodePointCount(name, nameChars) || nameChars == 0 || nameChars > 80) {
        err = "盘面名称无效";
        return false;
    }

    const auto& sz = data.get("size");
    const auto& center = data.get("center");
    if (!sz.isArray() || sz.a.size() != 2 || sz.a[0].asInt(0) != 1315 || sz.a[1].asInt(0) != 1197 ||
        !center.isArray() || center.a.size() != 2 || !center.a[0].isNumber() || !center.a[1].isNumber() ||
        center.a[0].n != 655.0 || center.a[1].n != 602.5) {
        err = "盘面尺寸或轴心不受支持";
        return false;
    }

    const auto& cal = data.get("calibration");
    if (!cal.isArray() || cal.a.size() != 2 || !finiteRange(cal.a[0], 0.8, 1.2) || !finiteRange(cal.a[1], 0.8, 1.2)) {
        err = "盘面校正无效";
        return false;
    }

    if (!ValidateWheelPngBase64(data.get("image").asStr(), err)) return false;

    std::set<std::string> seenCtrl;
    auto checkCtrl = [&](const Json& c, bool encoder) -> bool {
        if (!c.isObject()) { err = "控件定义无效"; return false; }
        std::string cid = c.get("id").asStr();
        if (!isValidCtrlId(cid) || !seenCtrl.insert(cid).second) { err = "控件标识无效或重复"; return false; }
        size_t labelChars = 0;
        if (!c.get("label").isString() || !Utf8CodePointCount(c.get("label").s, labelChars) || labelChars > 60 ||
            !finiteRange(c.get("x"), 0.0, 1315.0) || !finiteRange(c.get("y"), 0.0, 1197.0) ||
            (c.has("r") && !finiteRange(c.get("r"), 5.0, 90.0))) {
            err = "控件位置无效"; return false;
        }
        const auto& btns = c.get("b");
        if (!btns.isArray() || btns.a.size() > 32) { err = "按键编号应为 1–512"; return false; }
        for (const auto& bv : btns.a) {
            if (!intRange(bv, 1, 512)) { err = "按键编号应为 1–512"; return false; }
        }
        if (c.has("led")) {
            if (!intRange(c.get("led"), encoder ? 8 : 0, encoder ? 11 : 7)) { err = "按键灯索引无效"; return false; }
        }
        if (encoder && c.has("lightPoints")) {
            const auto& pts = c.get("lightPoints");
            if (!c.has("led") || !pts.isArray() || pts.a.size() < 3 || pts.a.size() > 64) { err = "旋钮灯位置无效"; return false; }
            for (const auto& pt : pts.a) {
                if (!pt.isArray() || pt.a.size() != 2 || !finiteRange(pt.a[0], 0.0, 1315.0) || !finiteRange(pt.a[1], 0.0, 1197.0)) {
                    err = "旋钮灯位置无效"; return false;
                }
            }
        }
        if (encoder && c.has("first") && !intRange(c.get("first"), 1, 501)) { err = "旋钮编号无效"; return false; }
        return true;
    };

    const auto& ctrls = data.get("controls");
    const auto& encs = data.get("encoders");
    if (!ctrls.isArray() || ctrls.a.size() > 48 || !encs.isArray() || encs.a.size() > 4) {
        err = "控件数量无效"; return false;
    }
    for (const auto& c : ctrls.a) if (!checkCtrl(c, false)) return false;
    for (const auto& c : encs.a) if (!checkCtrl(c, true)) return false;

    const auto& leds = data.get("ledShapes");
    if (!leds.isArray() || leds.a.size() > 32) { err = "转速灯数量无效"; return false; }
    for (size_t i = 0; i < leds.a.size(); ++i) {
        const auto& s = leds.a[i];
        const auto& pts = s.get("points");
        if (!s.isObject() || !intRange(s.get("led"), static_cast<int>(i), static_cast<int>(i)) ||
            !pts.isArray() || pts.a.size() < 3 || pts.a.size() > 64) {
            err = "转速灯位置无效"; return false;
        }
        for (const auto& pt : pts.a) {
            if (!pt.isArray() || pt.a.size() != 2 || !finiteRange(pt.a[0], 0.0, 1315.0) || !finiteRange(pt.a[1], 0.0, 1197.0)) {
                err = "转速灯位置无效"; return false;
            }
        }
    }
    if (data.has("ledStroke") && !finiteRange(data.get("ledStroke"), 0.5, 8.0)) {
        err = "转速灯描边无效"; return false;
    }
    const auto& dash = data.get("dashboard");
    if (!dash.isNull()) {
        if (!dash.isArray() || dash.a.size() != 4 ||
            !finiteRange(dash.a[0], 0.0, 1315.0) || !finiteRange(dash.a[1], 0.0, 1197.0) ||
            !finiteRange(dash.a[2], 1.0, 1315.0) || !finiteRange(dash.a[3], 1.0, 1197.0)) {
            err = "仪表位置无效"; return false;
        }
    }
    return true;
}

bool WheelStore::init(const std::wstring& appRoot, const std::wstring& dataRoot) {
    dataRoot_ = dataRoot;
    packsDir_ = dataRoot + L"\\assets\\wheel-packs";
    catalog_.clear();
    catalogOrder_.clear();

    std::string text;
    if (!ReadFileText(appRoot + L"\\assets\\wheel-catalog.json", text, 1024 * 1024)) return true;
    Json arr;
    if (!JsonParser::parse(text, arr) || !arr.isArray()) return false;
    for (const auto& item : arr.a) {
        if (!item.isObject()) continue;
        Entry e;
        e.id = item.get("id").asStr();
        e.name = item.get("name").asStr();
        e.url = item.get("url").asStr();
        e.sha256 = ToLowerAscii(item.get("sha256").asStr());
        e.source = "official";
        std::string urlErr;
        if (!IsSafeWheelId(e.id) || e.name.empty() || !IsHex64(e.sha256) || !AllowedWheelUrl(Utf8ToWide(e.url), 0, urlErr)) {
            continue;
        }
        if (catalog_.find(e.id) == catalog_.end()) {
            catalogOrder_.push_back(e.id);
        }
        catalog_[e.id] = std::move(e);
    }
    return true;
}

std::vector<WheelStore::Entry> WheelStore::readLocalEntries() const {
    std::vector<Entry> out;
    std::wstring indexPath = packsDir_ + L"\\local-index.json";
    if (!IsPlainPathNoReparse(indexPath)) return out;
    std::string text;
    if (!ReadFileText(indexPath, text, 512 * 1024)) return out;
    Json arr;
    if (!JsonParser::parse(text, arr) || !arr.isArray() || arr.a.size() > 64) return out;
    for (const auto& v : arr.a) {
        if (!v.isObject()) continue;
        Entry e;
        e.id = v.get("id").asStr();
        e.name = v.get("name").asStr();
        e.sha256 = ToLowerAscii(v.get("sha256").asStr());
        e.source = (v.get("source").asStr() == "official") ? "official" : "local";
        if (IsSafeWheelId(e.id) && !e.name.empty() && IsHex64(e.sha256)) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

bool WheelStore::findEntry(const std::string& id, Entry& out) const {
    for (const auto& le : readLocalEntries()) {
        if (le.id == id) {
            out = le;
            if (out.url.empty()) {
                auto it = catalog_.find(id);
                if (it != catalog_.end() && it->second.sha256 == out.sha256) {
                    out.url = it->second.url;
                }
            }
            return true;
        }
    }
    auto it = catalog_.find(id);
    if (it != catalog_.end()) { out = it->second; return true; }
    return false;
}

bool WheelStore::verifyPackBytes(const std::vector<uint8_t>& bytes, const Entry& item, std::string& err) const {
    if (bytes.size() > kWheelMaxBytes) { err = "盘面文件超过 8 MiB"; return false; }
    uint8_t digest[32]{};
    std::string hex;
    if (!Sha256Bytes(bytes.data(), bytes.size(), digest, &hex) || hex != item.sha256) {
        err = "盘面文件校验失败，请重试下载";
        return false;
    }
    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    Json data;
    if (!JsonParser::parse(text, data) || !data.isObject()) { err = "盘面数据无效"; return false; }
    if (data.get("id").asStr() != item.id) { err = "盘面文件标识与目录不一致"; return false; }
    return ValidateWheelPack(data, err);
}

bool WheelStore::isInstalled(const std::string& id) const {
    Entry item;
    if (!findEntry(id, item)) return false;
    std::wstring fp = packsDir_ + L"\\" + Utf8ToWide(item.id) + L".json";
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(fp.c_str(), GetFileExInfoStandard, &fad) ||
        (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        WinGuard lk(inflightMu_);
        installCache_.erase(item.id);
        return false;
    }
    uint64_t fsize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    uint64_t mtime = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
    {
        WinGuard lk(inflightMu_);
        auto it = installCache_.find(item.id);
        if (it != installCache_.end() &&
            it->second.size == fsize &&
            it->second.mtime == mtime &&
            it->second.expectedSha == item.sha256) {
            return it->second.valid;
        }
    }
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(fp, bytes, kWheelMaxBytes)) return false;
    std::string err;
    bool valid = verifyPackBytes(bytes, item, err);
    {
        WinGuard lk(inflightMu_);
        installCache_[item.id] = InstallCacheEntry{fsize, mtime, item.sha256, valid};
    }
    return valid;
}

Json WheelStore::list() const {
    std::vector<Entry> locals = readLocalEntries();
    std::map<std::string, Entry> localById;
    for (const auto& le : locals) localById[le.id] = le;

    std::vector<Entry> ordered;
    ordered.reserve(catalogOrder_.size() + locals.size());
    std::set<std::string> emitted;
    for (const auto& id : catalogOrder_) {
        auto lit = localById.find(id);
        if (lit != localById.end()) {
            ordered.push_back(lit->second);
        } else {
            auto cit = catalog_.find(id);
            if (cit != catalog_.end()) ordered.push_back(cit->second);
        }
        emitted.insert(id);
    }
    for (const auto& le : locals) {
        if (emitted.insert(le.id).second) {
            ordered.push_back(le);
        }
    }

    Json arr = Json::array();
    for (const auto& item : ordered) {
        Json row = Json::object();
        row["id"] = item.id;
        row["name"] = item.name;
        row["installed"] = isInstalled(item.id);
        row["sha256"] = item.sha256;
        row["source"] = item.source;
        arr.a.push_back(std::move(row));
    }
    Json out = Json::object();
    out["ok"] = true;
    out["faces"] = std::move(arr);
    return out;
}

Json WheelStore::downloadAndInstall(const std::string& id) {
    if (isInstalled(id)) {
        Json r = Json::object(); r["ok"] = true; r["id"] = id; return r;
    }
    Entry item;
    bool fallbackCatalog = false;
    if (!findEntry(id, item) || item.url.empty()) {
        auto cit = catalog_.find(id);
        if (cit == catalog_.end() || cit->second.url.empty()) {
            Json r = Json::object(); r["ok"] = false; r["error"] = "未找到可下载盘面"; return r;
        }
        item = cit->second;
        fallbackCatalog = true;
    }
    {
        WinGuard lk(inflightMu_);
        if (inflight_[id]) {
            Json r = Json::object(); r["ok"] = false; r["error"] = "该盘面正在下载中"; return r;
        }
        inflight_[id] = true;
    }
    struct Guard {
        WinLock& m; std::map<std::string, bool>& map; std::string key;
        ~Guard() { WinGuard lk(m); map.erase(key); }
    } guard{inflightMu_, inflight_, id};

    HttpDownloadOptions opts;
    opts.userAgent = L"SimRacingOverlay-wheel-pack";
    opts.accept = L"application/json, application/octet-stream";
    opts.maxBytes = kWheelMaxBytes;
    opts.maxRedirects = 4;
    opts.timeoutMs = 30000;
    opts.allowUrl = AllowedWheelUrl;

    auto res = HttpDownloadHttps(Utf8ToWide(item.url), opts);
    if (!res.ok) {
        Json r = Json::object(); r["ok"] = false; r["error"] = res.error; return r;
    }
    std::string err;
    if (!verifyPackBytes(res.bytes, item, err)) {
        Json r = Json::object(); r["ok"] = false; r["error"] = err; return r;
    }
    std::wstring dst = packsDir_ + L"\\" + Utf8ToWide(item.id) + L".json";
    if (!WriteFileAtomic(dst, res.bytes.data(), res.bytes.size(), true)) {
        Json r = Json::object(); r["ok"] = false; r["error"] = "无法保存盘面缓存文件"; return r;
    }
    if (fallbackCatalog) {
        WinGuard lk(inflightMu_);
        auto records = readLocalEntries();
        bool changed = false;
        for (auto it = records.begin(); it != records.end(); ) {
            if (it->id == item.id && it->sha256 != item.sha256) {
                it = records.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) {
            Json idx = Json::array();
            for (const auto& rec : records) {
                Json row = Json::object();
                row["id"] = rec.id; row["name"] = rec.name; row["source"] = rec.source; row["sha256"] = rec.sha256;
                idx.a.push_back(std::move(row));
            }
            WriteTextAtomic(packsDir_ + L"\\local-index.json", idx.dump(2) + "\n", true);
        }
    }
    Json r = Json::object();
    r["ok"] = true;
    r["id"] = item.id;
    return r;
}

Json WheelStore::importLocal(const Json& data, const std::string& source) {
    std::string err;
    if (!ValidateWheelPack(data, err)) {
        Json r = Json::object(); r["ok"] = false; r["error"] = err; return r;
    }
    WinGuard lk(inflightMu_);
    std::string id = data.get("id").asStr();
    std::string name = data.get("name").asStr();

    auto cleanControl = [](const Json& c, bool encoder) {
        Json out = Json::object();
        out["id"] = c.get("id").asStr();
        out["label"] = c.get("label").asStr();
        out["x"] = c.get("x");
        out["y"] = c.get("y");
        out["r"] = c.has("r") ? c.get("r") : Json(35);
        Json btns = Json::array();
        std::set<int> seenBtn;
        for (const auto& bv : c.get("b").a) {
            int bn = bv.asInt(0);
            if (seenBtn.insert(bn).second) btns.a.push_back(bn);
        }
        out["b"] = std::move(btns);
        if (c.has("led")) out["led"] = c.get("led").asInt(0);
        if (encoder && c.has("lightPoints")) {
            Json pts = Json::array();
            for (const auto& pt : c.get("lightPoints").a) {
                Json pair = Json::array();
                pair.a.push_back(pt.a[0]);
                pair.a.push_back(pt.a[1]);
                pts.a.push_back(std::move(pair));
            }
            out["lightPoints"] = std::move(pts);
        }
        if (encoder && c.has("first")) out["first"] = c.get("first").asInt(0);
        return out;
    };

    Json controls = Json::array();
    for (const auto& c : data.get("controls").a) controls.a.push_back(cleanControl(c, false));
    Json encoders = Json::array();
    for (const auto& c : data.get("encoders").a) encoders.a.push_back(cleanControl(c, true));

    Json ledShapes = Json::array();
    for (size_t i = 0; i < data.get("ledShapes").a.size(); ++i) {
        const auto& s = data.get("ledShapes").a[i];
        Json shape = Json::object();
        shape["led"] = static_cast<int>(i);
        Json pts = Json::array();
        for (const auto& pt : s.get("points").a) {
            Json pair = Json::array();
            pair.a.push_back(pt.a[0]);
            pair.a.push_back(pt.a[1]);
            pts.a.push_back(std::move(pair));
        }
        shape["points"] = std::move(pts);
        ledShapes.a.push_back(std::move(shape));
    }

    Json sanitized = Json::object();
    sanitized["schemaVersion"] = 1;
    sanitized["id"] = id;
    sanitized["name"] = name;
    sanitized["size"] = Json::array({Json(1315), Json(1197)});
    sanitized["center"] = Json::array({Json(655), Json(602.5)});
    sanitized["calibration"] = Json::array({data.get("calibration").a[0], data.get("calibration").a[1]});
    sanitized["image"] = data.get("image").asStr();
    sanitized["controls"] = std::move(controls);
    sanitized["encoders"] = std::move(encoders);
    sanitized["ledShapes"] = std::move(ledShapes);
    sanitized["ledStroke"] = data.has("ledStroke") ? data.get("ledStroke") : Json(7);
    if (!data.get("dashboard").isNull()) {
        const auto& d = data.get("dashboard").a;
        sanitized["dashboard"] = Json::array({d[0], d[1], d[2], d[3]});
    } else {
        sanitized["dashboard"] = nullptr;
    }

    std::string serialized = sanitized.dump() + "\n";
    if (serialized.size() > kWheelMaxBytes) {
        Json r = Json::object(); r["ok"] = false; r["error"] = "盘面文件超过 8 MiB"; return r;
    }
    std::string sha = Sha256Hex(serialized);
    auto records = readLocalEntries();
    records.erase(std::remove_if(records.begin(), records.end(), [&](const Entry& e) { return e.id == id; }), records.end());
    if (records.size() >= 64) {
        Json r = Json::object(); r["ok"] = false; r["error"] = "本地盘面最多保留 64 款"; return r;
    }
    Entry ne;
    ne.id = id; ne.name = name; ne.sha256 = sha;
    ne.source = (source == "official") ? "official" : "local";
    records.push_back(std::move(ne));

    Json idx = Json::array();
    for (const auto& rec : records) {
        Json row = Json::object();
        row["id"] = rec.id; row["name"] = rec.name; row["source"] = rec.source; row["sha256"] = rec.sha256;
        idx.a.push_back(std::move(row));
    }
    std::wstring packFile = packsDir_ + L"\\" + Utf8ToWide(id) + L".json";
    std::wstring indexFile = packsDir_ + L"\\local-index.json";
    if (!WriteTextAtomic(packFile, serialized, true) || !WriteTextAtomic(indexFile, idx.dump(2) + "\n", true)) {
        Json r = Json::object(); r["ok"] = false; r["error"] = "写入本地盘面失败"; return r;
    }
    Json r = Json::object();
    r["ok"] = true; r["id"] = id; r["source"] = (source == "official") ? "official" : "local";
    return r;
}

// ============================================================================
// 2. ComponentHost
// ============================================================================

void ComponentHost::init(const std::wstring& dataRoot) {
    dataRoot_ = dataRoot;
}

std::wstring ComponentHost::activeFile() const {
    return dataRoot_ + L"\\assets\\components\\active.json";
}

bool ComponentHost::InspectPackage(const Json& input, std::string& err) {
    if (!input.isObject() || input.get("schema").asInt(0) != 1 ||
        input.get("kind").asStr() != "simracingoverlay-components" ||
        input.get("apiVersion").asInt(0) != 1 ||
        !IsSafeCompId(input.get("id").asStr()) ||
        !UpdateService::IsValidVersion(input.get("version").asStr())) {
        err = "组件包身份或API版本无效";
        return false;
    }
    const auto& files = input.get("files");
    const auto& entries = input.get("entries");
    const auto& defs = input.get("definitions");
    if (!files.isObject() || !entries.isArray() || entries.a.empty() || entries.a.size() > 32 ||
        !defs.isArray() || defs.a.empty()) {
        err = "组件包缺少入口或定义清单";
        return false;
    }
    if (files.o.size() > 32 || files.o.size() != entries.a.size()) {
        err = "组件入口与文件必须一一对应";
        return false;
    }
    std::set<std::string> entrySet;
    for (const auto& e : entries.a) {
        if (!e.isString() || !IsSafeJsFile(e.s) || !files.has(e.s) || !entrySet.insert(e.s).second) {
            err = "组件入口与文件必须一一对应";
            return false;
        }
        const auto& code = files.get(e.s);
        if (!code.isString() || code.s.size() > 2u * 1024u * 1024u) {
            err = "组件脚本名称或大小无效";
            return false;
        }
        std::string syntaxErr;
        if (!ValidateBasicJsSyntax(code.s, syntaxErr)) {
            err = "组件脚本语法无效：" + e.s + "：" + syntaxErr;
            return false;
        }
    }
    if (input.dump().size() > kJsonPackMaxBytes) {
        err = "组件包超过12MiB";
        return false;
    }
    std::set<std::string> seen;
    for (const auto& d : defs.a) {
        if (!d.isObject()) { err = "组件定义清单无效"; return false; }
        std::string kind = d.get("kind").asStr();
        if (kind != "component" && kind != "algorithm" && kind != "presentation" && kind != "animation" && kind != "theme") {
            err = "组件定义清单无效";
            return false;
        }
        std::string id = d.get("id").asStr();
        if (!IsSafeCompId(id) || !d.get("label").isString() || !d.get("contract").isString() ||
            !d.get("version").isString() || !d.get("requires").isArray() || !d.get("provides").isArray()) {
            err = "组件定义清单无效";
            return false;
        }
        for (const auto& req : d.get("requires").a) {
            if (!req.isString()) { err = "组件定义清单无效"; return false; }
        }
        for (const auto& prov : d.get("provides").a) {
            if (!prov.isString()) { err = "组件定义清单无效"; return false; }
        }
        if (!seen.insert(kind + ":" + id).second) {
            err = "组件定义清单重复";
            return false;
        }
    }
    return true;
}

Json ComponentHost::readSnapshot(std::string& err) const {
    std::wstring fp = activeFile();
    if (!IsPlainPathNoReparse(fp)) { err = "组件路径不能通过链接"; return Json(); }
    if (!FileExists(fp)) {
        Json def = Json::object();
        def["schema"] = 1;
        def["apiVersion"] = 1;
        def["revision"] = "builtin";
        def["generation"] = "";
        def["packages"] = Json::array();
        def["selection"] = Json::object();
        return def;
    }
    std::string text;
    if (!ReadFileText(fp, text, 4u * 1024u * 1024u)) { err = "无法读取组件配置"; return Json(); }
    Json v;
    if (!JsonParser::parse(text, v) || !v.isObject() || v.get("schema").asInt(0) != 1 ||
        v.get("apiVersion").asInt(0) != 1 || !v.get("revision").isString() || !v.get("packages").isArray()) {
        err = "组件配置无效，请恢复内置组件";
        return Json();
    }
    std::string gen = v.get("generation").asStr();
    if (!gen.empty() && !IsLowerHex64(gen)) {
        err = "组件配置无效，请恢复内置组件";
        return Json();
    }
    for (const auto& p : v.get("packages").a) {
        if (!p.isObject() || !IsSafeCompId(p.get("id").asStr()) || !p.get("entries").isArray() || p.get("entries").a.empty()) {
            err = "组件配置无效，请恢复内置组件";
            return Json();
        }
        for (const auto& e : p.get("entries").a) {
            if (!e.isString() || !IsSafeJsFile(e.s)) {
                err = "组件配置无效，请恢复内置组件";
                return Json();
            }
        }
    }
    return v;
}

std::vector<Json> ComponentHost::readPackages(const Json& snapshot, std::string& err) const {
    std::vector<Json> out;
    std::string gen = snapshot.get("generation").asStr();
    const auto& pkgs = snapshot.get("packages");
    if (!pkgs.isArray()) return out;
    for (const auto& meta : pkgs.a) {
        if (!meta.isObject()) continue;
        std::string pid = meta.get("id").asStr();
        if (!IsSafeCompId(pid)) { err = "组件配置无效，请恢复内置组件"; return {}; }
        Json full = meta;
        full["kind"] = "simracingoverlay-components";
        full["schema"] = 1;
        full["apiVersion"] = 1;
        Json files = Json::object();
        for (const auto& ent : meta.get("entries").a) {
            if (!ent.isString() || !IsSafeJsFile(ent.s)) { err = "组件配置无效"; return {}; }
            std::wstring p = dataRoot_ + L"\\assets\\components\\" + Utf8ToWide(gen) + L"\\" + Utf8ToWide(pid) + L"\\" + Utf8ToWide(ent.s);
            if (!IsPlainPathNoReparse(p)) { err = "组件路径不能通过链接"; return {}; }
            std::string code;
            if (!ReadFileText(p, code, 2u * 1024u * 1024u)) { err = "组件脚本缺失：" + ent.s; return {}; }
            files[ent.s] = std::move(code);
        }
        full["files"] = std::move(files);
        out.push_back(std::move(full));
    }
    return out;
}

Json ComponentHost::stageActivate(
    const Json& pack,
    const std::string& source,
    const std::function<Json(const Json& selection, const std::vector<Json>& packs)>& validateSelection,
    std::string& err) {
    if (!InspectPackage(pack, err)) return Json();
    Json prev = readSnapshot(err);
    if (!err.empty()) return Json();
    auto packs = readPackages(prev, err);
    if (!err.empty()) return Json();

    std::string newId = pack.get("id").asStr();
    packs.erase(std::remove_if(packs.begin(), packs.end(), [&](const Json& p) { return p.get("id").asStr() == newId; }), packs.end());
    packs.push_back(pack);

    Json selVal = validateSelection ? validateSelection(prev.get("selection"), packs) : Json::object();
    if (!selVal.get("ok").asBool(false)) {
        err = selVal.get("error").asStr("组件选择不兼容") + "；请先切换兼容组合";
        return Json();
    }

    Json arr = Json::array();
    for (const auto& p : packs) arr.a.push_back(p);
    std::string gen = Sha256Hex(arr.dump());
    std::wstring genDir = dataRoot_ + L"\\assets\\components\\" + Utf8ToWide(gen);
    for (const auto& p : packs) {
        std::string pid = p.get("id").asStr();
        for (const auto& ent : p.get("entries").a) {
            std::string name = ent.asStr();
            std::wstring fp = genDir + L"\\" + Utf8ToWide(pid) + L"\\" + Utf8ToWide(name);
            std::string code = p.get("files").get(name).asStr();
            if (FileExists(fp)) {
                if (!IsPlainPathNoReparse(fp)) {
                    err = "组件路径不能通过链接";
                    return Json();
                }
                std::string existing;
                if (!ReadFileText(fp, existing, 2u * 1024u * 1024u) || existing != code) {
                    err = "组件代际内容发生变化";
                    return Json();
                }
            } else if (!WriteTextAtomic(fp, code, true)) {
                err = "无法写入组件文件：" + name;
                return Json();
            }
        }
    }

    Json metaArr = Json::array();
    for (const auto& p : packs) {
        Json m = p;
        m.o.erase("files");
        m["source"] = (p.get("id").asStr() == newId) ? source : p.get("source").asStr("local");
        metaArr.a.push_back(std::move(m));
    }
    Json next = Json::object();
    next["schema"] = 1;
    next["apiVersion"] = 1;
    next["revision"] = RandomHex(16);
    next["generation"] = gen;
    next["selection"] = selVal.get("selection").isObject() ? selVal.get("selection") : prev.get("selection");
    next["packages"] = std::move(metaArr);
    if (!WriteTextAtomic(activeFile(), next.dump(2) + "\n", true)) {
        err = "无法保存组件配置";
        return Json();
    }
    return next;
}

Json ComponentHost::restoreBaseline(std::string& err) {
    Json next = Json::object();
    next["schema"] = 1;
    next["apiVersion"] = 1;
    next["revision"] = RandomHex(16);
    next["generation"] = "";
    next["selection"] = Json::object();
    next["packages"] = Json::array();
    if (!WriteTextAtomic(activeFile(), next.dump(2) + "\n", true)) {
        err = "无法恢复内置组件";
        return Json();
    }
    return next;
}

bool ComponentHost::restoreSnapshot(const Json& previous, const std::string& expectedRevision, std::string& err) {
    Json cur = readSnapshot(err);
    if (!err.empty()) return false;
    if (cur.get("revision").asStr() != expectedRevision) {
        err = "组件配置已变化，不能恢复旧选择";
        return false;
    }
    return WriteTextAtomic(activeFile(), previous.dump(2) + "\n", true);
}

bool ComponentHost::writeSelection(const Json& currentSnapshot, const Json& validatedSelection, Json& outNext, std::string& err) {
    Json latest = readSnapshot(err);
    if (!err.empty()) return false;
    if (latest.get("revision").asStr() != currentSnapshot.get("revision").asStr()) {
        err = "组件配置已变化，请重新载入后应用";
        return false;
    }
    outNext = latest;
    outNext["selection"] = validatedSelection;
    outNext["revision"] = RandomHex(16);
    if (!WriteTextAtomic(activeFile(), outNext.dump(2) + "\n", true)) {
        err = "无法写入组件选择";
        return false;
    }
    return true;
}

// ============================================================================
// 3. UpdateService
// ============================================================================

bool UpdateService::IsValidVersion(const std::string& v) {
    int parts = 0;
    size_t i = 0;
    while (i < v.size()) {
        size_t dot = v.find('.', i);
        std::string seg = (dot == std::string::npos) ? v.substr(i) : v.substr(i, dot - i);
        if (seg.empty() || seg.size() > 6) return false;
        if (seg.size() > 1 && seg[0] == '0') return false;
        for (char c : seg) if (c < '0' || c > '9') return false;
        ++parts;
        if (dot == std::string::npos) break;
        i = dot + 1;
    }
    return parts == 3;
}

int UpdateService::CompareVersion(const std::string& a, const std::string& b) {
    auto split = [](const std::string& s) {
        int out[3]{0, 0, 0};
        sscanf_s(s.c_str(), "%d.%d.%d", &out[0], &out[1], &out[2]);
        return std::array<int, 3>{out[0], out[1], out[2]};
    };
    auto va = split(a), vb = split(b);
    for (int i = 0; i < 3; ++i) {
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    }
    return 0;
}

namespace {

bool ReadInstallReceipt(const std::wstring& path, Json& outReceipt) {
    if (path.empty() || !IsPlainPathNoReparse(path) || !FileExists(path)) return false;
    std::string text;
    if (!ReadFileText(path, text, 64 * 1024)) return false;
    Json val;
    if (!JsonParser::parse(text, val) || !val.isObject()) return false;
    if (val.get("schema").asInt(0) != 1 ||
        !IsLowerHex32(val.get("attemptId").asStr()) ||
        !UpdateService::IsValidVersion(val.get("version").asStr())) {
        return false;
    }
    outReceipt = std::move(val);
    return true;
}

Json BuildInstallStateJson(const Json& val) {
    Json out = Json::object();
    out["phase"] = val.get("phase").asStr();
    out["attemptId"] = val.get("attemptId").asStr();
    out["version"] = val.get("version").asStr();
    out["message"] = val.get("message").asStr();
    auto intOrNull = [](const Json& v) -> Json {
        if (v.isNumber() && std::isfinite(v.n) && std::floor(v.n) == v.n) return Json(v.asInt64(0));
        return Json(nullptr);
    };
    out["copied"] = intOrNull(val.get("copied"));
    out["total"] = intOrNull(val.get("total"));
    return out;
}

}  // namespace

UpdateService::Impl::Impl() {
    idleEv_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    stopEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

UpdateService::Impl::~Impl() {
    if (idleEv_) { CloseHandle(idleEv_); idleEv_ = nullptr; }
    if (stopEv_) { CloseHandle(stopEv_); stopEv_ = nullptr; }
}

UpdateService::UpdateService() : impl_(std::make_shared<Impl>()) {}

UpdateService::~UpdateService() {
    dispose();
}

void UpdateService::init(HMODULE selfMod, int certResId, const std::wstring& appRoot,
                         const std::wstring& dataRoot, const std::string& currentVersion,
                         ComponentHost* compHost, WheelStore* wheelStore, StateCb onState) {
    auto self = impl_;
    if (!self) {
        impl_ = std::make_shared<Impl>();
        self = impl_;
    }
    WinGuard lk(self->mu_);
    self->disposed_ = false;
    if (self->stopEv_) ResetEvent(self->stopEv_);
    self->appRoot_ = appRoot;
    self->dataRoot_ = dataRoot;
    self->currentVersion_ = IsValidVersion(currentVersion) ? currentVersion : "1.9.2";
    self->compHost_ = compHost;
    self->wheelStore_ = wheelStore;
    self->onState_ = std::move(onState);
    self->certDer_.clear();

    // Load embedded release certificate (PEM or DER)
    HRSRC res = FindResourceW(selfMod, MAKEINTRESOURCEW(certResId), RT_RCDATA);
    if (res) {
        HGLOBAL h = LoadResource(selfMod, res);
        DWORD sz = SizeofResource(selfMod, res);
        const char* p = static_cast<const char*>(LockResource(h));
        if (p && sz > 0) {
            DWORD derLen = 0;
            if (CryptStringToBinaryA(p, sz, CRYPT_STRING_ANY, nullptr, &derLen, nullptr, nullptr) && derLen > 0) {
                self->certDer_.resize(derLen);
                if (CryptStringToBinaryA(p, sz, CRYPT_STRING_ANY, self->certDer_.data(), &derLen, nullptr, nullptr)) {
                    self->certDer_.resize(derLen);
                } else {
                    self->certDer_.clear();
                }
            } else {
                self->certDer_.assign(reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p) + sz);
            }
        }
    }

    self->state_ = Json::object();
    self->state_["phase"] = "idle";
    self->state_["currentVersion"] = self->currentVersion_;
    self->state_["effectiveVersion"] = self->currentVersion_;
    self->state_["available"] = false;
    self->state_["verified"] = false;
    self->state_["release"] = nullptr;
    self->state_["canHotfix"] = false;
    self->state_["canSetup"] = false;
    self->state_["pending"] = nullptr;
    self->state_["active"] = nullptr;
    self->state_["message"] = "尚未检查更新";
    self->state_["error"] = nullptr;
    self->state_["checkedAt"] = nullptr;

    // Inspect previous install-state.json receipt from stable dataRoot first (fall back to exe dir for legacy Setup)
    Json prevInstall;
    std::wstring receiptPath = (!self->dataRoot_.empty() ? self->dataRoot_ : self->appRoot_) + L"\\runtime\\updates\\install-state.json";
    bool hasReceipt = ReadInstallReceipt(receiptPath, prevInstall);
    if (!hasReceipt) {
        std::wstring selfDir = GetSelfExeDir();
        if (!selfDir.empty()) {
            std::wstring altPath = selfDir + L"\\runtime\\updates\\install-state.json";
            if (ReadInstallReceipt(altPath, prevInstall)) {
                receiptPath = altPath;
                hasReceipt = true;
            }
        }
    }
    if (hasReceipt) {
        std::string ph = prevInstall.get("phase").asStr();
        if (ph == "restarting" && prevInstall.get("version").asStr() == self->currentVersion_) {
            prevInstall["phase"] = "completed";
            prevInstall["message"] = "已更新到 " + self->currentVersion_ + "，应用已重新启动。";
            prevInstall["completedAt"] = WideToUtf8(FormatIsoUtcNow());
            WriteTextAtomic(receiptPath, prevInstall.dump(2) + "\n", true);
            ph = "completed";
        }
        self->state_["installation"] = BuildInstallStateJson(prevInstall);
        std::string msg = prevInstall.get("message").asStr();
        if (ph == "error") {
            self->state_["phase"] = "error";
            self->state_["error"] = msg;
            self->state_["message"] = msg;
        } else if (ph == "completed") {
            self->state_["message"] = msg;
        }
    }
}

void UpdateService::dispose() {
    auto self = impl_;
    if (!self) return;
    HANDLE idleEv = nullptr;
    {
        WinGuard lk(self->mu_);
        self->disposed_ = true;
        self->onState_ = nullptr;
        self->compHost_ = nullptr;
        self->wheelStore_ = nullptr;
        if (self->stopEv_) SetEvent(self->stopEv_);
        idleEv = self->idleEv_;
    }
    if (idleEv) {
        WaitForSingleObject(idleEv, 3000);
    }
}

Json UpdateService::ReadActiveModules(const Impl& impl) {
    std::wstring fp = impl.dataRoot_ + L"\\assets\\modules\\active.json";
    if (!IsPlainPathNoReparse(fp) || !FileExists(fp)) return Json(nullptr);
    std::string text;
    if (!ReadFileText(fp, text, 512 * 1024)) return Json(nullptr);
    Json a;
    if (!JsonParser::parse(text, a) || !a.isObject()) return Json(nullptr);
    if (!IsValidVersion(a.get("version").asStr()) || a.get("baseVersion").asStr() != impl.currentVersion_ ||
        !IsHex64(a.get("generation").asStr())) return Json(nullptr);
    std::string src = a.get("source").asStr();
    if (src != "official" && src != "local") return Json(nullptr);
    return a;
}

Json UpdateService::ComponentStateJson(const Impl& impl) {
    Json out = Json::object();
    if (!impl.compHost_) { out["packages"] = Json::array(); out["error"] = nullptr; return out; }
    std::string err;
    Json cur = impl.compHost_->readSnapshot(err);
    if (!err.empty()) {
        out["packages"] = Json::array();
        out["error"] = err;
        return out;
    }
    Json pkgs = Json::array();
    for (const auto& p : cur.get("packages").a) {
        Json item = Json::object();
        item["id"] = p.get("id").asStr();
        item["version"] = p.get("version").asStr();
        item["source"] = p.get("source").asStr("local");
        pkgs.a.push_back(std::move(item));
    }
    out["packages"] = std::move(pkgs);
    out["revision"] = cur.get("revision").asStr("builtin");
    out["error"] = nullptr;
    return out;
}

Json UpdateService::SnapshotLocked(const Impl& impl) {
    Json out = impl.state_;
    Json active = ReadActiveModules(impl);
    out["components"] = ComponentStateJson(impl);
    if (active.isObject()) {
        Json act = Json::object();
        act["version"] = active.get("version").asStr();
        act["source"] = active.get("source").asStr();
        act["files"] = active.get("files").isArray() ? active.get("files") : Json::array();
        out["active"] = std::move(act);
        out["effectiveVersion"] = active.get("version").asStr();
        bool off = (active.get("schema").asInt(0) == 2 && active.get("source").asStr() == "official" &&
                    CompareVersion(active.get("version").asStr(), impl.currentVersion_) > 0);
        out["officialVersion"] = off ? active.get("version").asStr() : impl.currentVersion_;
    } else {
        out["active"] = nullptr;
        out["effectiveVersion"] = impl.currentVersion_;
        out["officialVersion"] = impl.currentVersion_;
    }
    return out;
}

Json UpdateService::snapshot() const {
    auto self = impl_;
    if (!self) return Json::object();
    WinGuard lk(self->mu_);
    return SnapshotLocked(*self);
}

void UpdateService::TakePublishLocked(const Impl& impl, Json& outSnap, StateCb& outCb) {
    if (impl.disposed_ || !impl.onState_) {
        outCb = nullptr;
        return;
    }
    outSnap = SnapshotLocked(impl);
    outCb = impl.onState_;
}

void UpdateService::PublishState(const Json& snap, const StateCb& cb) {
    if (cb) cb(snap);
}

bool UpdateService::VerifyManifestSignature(
    const Impl& impl,
    const std::vector<uint8_t>& manifestBytes,
    const std::vector<uint8_t>& sigBytes,
    const std::string& targetVersion,
    Json& outManifest,
    std::string& err) {
    if (impl.certDer_.empty()) { err = "应用缺少内置发布证书"; return false; }
    uint8_t certHash[32]{};
    std::string certHex;
    if (!Sha256Bytes(impl.certDer_.data(), impl.certDer_.size(), certHash, &certHex) || certHex != kExpectedCertSha256) {
        err = "发布证书与应用内置指纹不匹配";
        return false;
    }

    PCCERT_CONTEXT cert = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                                       impl.certDer_.data(), static_cast<DWORD>(impl.certDer_.size()));
    if (!cert) { err = "发布证书解析失败"; return false; }

    // Check validity period and self-signed integrity
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    if (CertVerifyTimeValidity(&nowFt, cert->pCertInfo) != 0) {
        CertFreeCertificateContext(cert);
        err = "发布证书已超出有效期";
        return false;
    }
    if (!CertCompareCertificateName(X509_ASN_ENCODING, &cert->pCertInfo->Issuer, &cert->pCertInfo->Subject) ||
        !CryptVerifyCertificateSignatureEx(0, X509_ASN_ENCODING, CRYPT_VERIFY_CERT_SIGN_SUBJECT_CERT,
                                           const_cast<PCERT_CONTEXT>(cert),
                                           CRYPT_VERIFY_CERT_SIGN_ISSUER_CERT,
                                           const_cast<PCERT_CONTEXT>(cert), 0, nullptr)) {
        CertFreeCertificateContext(cert);
        err = "发布证书自签名无效";
        return false;
    }

    BCRYPT_KEY_HANDLE hPubKey = nullptr;
    BOOL imported = CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, &cert->pCertInfo->SubjectPublicKeyInfo, 0, nullptr, &hPubKey);
    CertFreeCertificateContext(cert);
    if (!imported || !hPubKey) { err = "无法导入发布证书公钥"; return false; }

    // Verify algorithm is RSA and key length >= 3072
    wchar_t algName[32]{};
    DWORD cbAlg = 0;
    DWORD keyBits = 0, cbOut = 0;
    if (BCryptGetProperty(hPubKey, BCRYPT_ALGORITHM_NAME, reinterpret_cast<PUCHAR>(algName), sizeof(algName), &cbAlg, 0) != 0 ||
        wcscmp(algName, BCRYPT_RSA_ALGORITHM) != 0 ||
        BCryptGetProperty(hPubKey, BCRYPT_KEY_STRENGTH, reinterpret_cast<PUCHAR>(&keyBits), sizeof(keyBits), &cbOut, 0) != 0 ||
        keyBits < 3072) {
        BCryptDestroyKey(hPubKey);
        err = "发布证书信任锚无效";
        return false;
    }
    if (sigBytes.size() != static_cast<size_t>(keyBits / 8)) {
        BCryptDestroyKey(hPubKey);
        err = "更新清单签名长度无效";
        return false;
    }

    uint8_t digest[32]{};
    if (!Sha256Bytes(manifestBytes.data(), manifestBytes.size(), digest)) {
        BCryptDestroyKey(hPubKey);
        err = "无法计算清单摘要";
        return false;
    }

    BCRYPT_PKCS1_PADDING_INFO pad{};
    pad.pszAlgId = BCRYPT_SHA256_ALGORITHM;
    NTSTATUS st = BCryptVerifySignature(hPubKey, &pad, digest, sizeof(digest),
                                        const_cast<PUCHAR>(sigBytes.data()), static_cast<ULONG>(sigBytes.size()),
                                        BCRYPT_PAD_PKCS1);
    BCryptDestroyKey(hPubKey);
    if (st != 0) {
        err = "更新清单签名校验失败";
        return false;
    }

    std::string text(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size());
    if (!JsonParser::parse(text, outManifest) || !outManifest.isObject()) {
        err = "更新清单 JSON 无效";
        return false;
    }
    if (outManifest.get("schema").asInt(0) != 2 ||
        outManifest.get("appId").asStr() != "SimRacingOverlay" ||
        outManifest.get("repo").asStr() != kRepo ||
        outManifest.get("platform").asStr() != "win32" ||
        outManifest.get("arch").asStr() != "x64" ||
        outManifest.get("channel").asStr() != "stable" ||
        outManifest.get("version").asStr() != targetVersion) {
        err = "签名清单与本应用或发布版本不匹配";
        return false;
    }
    const auto& arts = outManifest.get("artifacts");
    if (!arts.isArray() || arts.a.empty() || arts.a.size() > 30) {
        err = "更新清单缺少有效资产";
        return false;
    }
    std::set<std::string> seenNames, seenKinds;
    for (const auto& entry : arts.a) {
        if (!entry.isObject()) { err = "更新清单资产条目无效"; return false; }
        std::string kind = entry.get("kind").asStr();
        std::string name = entry.get("name").asStr();
        std::string sha = entry.get("sha256").asStr();
        int64_t sz = entry.get("size").asInt64(0);
        if (!IsValidArtifactName(name) || !IsLowerHex64(sha) || sz <= 0) {
            err = "更新清单资产格式无效：" + name;
            return false;
        }
        if (!seenNames.insert(ToLowerAscii(name)).second) {
            err = "更新清单存在重复资产名：" + name;
            return false;
        }
        if (kind == "setup" || kind == "portable" || kind == "hotfix") {
            if (!seenKinds.insert(kind).second) {
                err = "更新清单存在重复资产类型：" + kind;
                return false;
            }
        }
    }
    return true;
}

bool UpdateService::RecordTrust(const Impl& impl, const std::string& targetVersion, const std::vector<uint8_t>& manifestBytes, std::string& err) {
    std::wstring trustDir = impl.dataRoot_ + L"\\update-trust\\win32-x64-stable";
    if (!IsPlainPathNoReparse(trustDir) || !EnsureDir(trustDir)) {
        err = "无法访问更新信任目录";
        return false;
    }
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((trustDir + L"\\*.sha256").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string fn = WideToUtf8(fd.cFileName);
            if (fn.size() > 7 && fn.compare(fn.size() - 7, 7, ".sha256") == 0) {
                std::string ver = fn.substr(0, fn.size() - 7);
                if (IsValidVersion(ver) && CompareVersion(ver, targetVersion) > 0) {
                    FindClose(h);
                    err = "此签名版本早于已验证的发布版本";
                    return false;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    uint8_t d[32]{};
    std::string hex;
    Sha256Bytes(manifestBytes.data(), manifestBytes.size(), d, &hex);
    std::wstring dst = trustDir + L"\\" + Utf8ToWide(targetVersion) + L".sha256";
    if (FileExists(dst)) {
        std::string existing;
        if (!ReadFileText(dst, existing, 128) || existing != hex) {
            err = "此版本与此前验证的清单不同，拒绝替换已发布版本";
            return false;
        }
        return true;
    }
    return WriteTextAtomic(dst, hex, true);
}

struct UpdateOpGuard {
    std::shared_ptr<UpdateService::Impl> impl;
    bool entered = false;
    explicit UpdateOpGuard(std::shared_ptr<UpdateService::Impl> p) : impl(std::move(p)) {
        if (!impl) return;
        WinGuard lk(impl->mu_);
        if (impl->disposed_) return;
        if (++impl->activeOps_ == 1 && impl->idleEv_) ResetEvent(impl->idleEv_);
        entered = true;
    }
    ~UpdateOpGuard() {
        if (!entered || !impl) return;
        WinGuard lk(impl->mu_);
        if (--impl->activeOps_ == 0 && impl->idleEv_) SetEvent(impl->idleEv_);
    }
};

static Json MakeUpdateDisposedResult() {
    Json r = Json::object();
    r["ok"] = false;
    r["error"] = "更新服务已退出";
    r["state"] = Json::object();
    return r;
}

Json UpdateService::MakeErrWithSelf(const std::shared_ptr<Impl>& self, const char* msg) {
    Json r = Json::object();
    r["ok"] = false;
    r["error"] = msg;
    if (self) {
        WinGuard lk(self->mu_);
        r["state"] = self->disposed_ ? Json::object() : SnapshotLocked(*self);
    } else {
        r["state"] = Json::object();
    }
    return r;
}

Json UpdateService::check(bool force) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    {
        WinGuard lk(self->mu_);
        if (!force && (self->stagedSetup_.active || self->pending_.active || (NowMonotonicMs() - self->lastCheckAt_ < 60000.0))) {
            Json r = Json::object(); r["ok"] = true; r["state"] = SnapshotLocked(*self); return r;
        }
    }
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    std::string officialVer;
    std::string curVer;
    std::wstring dataRootCopy;
    bool needCleanupPkgs = false;
    {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            if (self->stagedSetup_.active) needCleanupPkgs = true;
            self->stagedSetup_ = PendingItem{};
            self->pending_ = PendingItem{};
            self->hasTrusted_ = false;
            self->trustedArtifacts_.clear();
            self->state_["phase"] = "checking";
            self->state_["pending"] = nullptr;
            self->state_["error"] = nullptr;
            self->state_["message"] = "正在检查正式 Release…";
            curVer = self->currentVersion_;
            dataRootCopy = self->dataRoot_;
            Json active = ReadActiveModules(*self);
            bool off = (active.isObject() && active.get("schema").asInt(0) == 2 &&
                        active.get("source").asStr() == "official" &&
                        CompareVersion(active.get("version").asStr(), curVer) > 0);
            officialVer = off ? active.get("version").asStr() : curVer;
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
    }
    if (needCleanupPkgs) {
        CleanupOldUpdatePkgs(dataRootCopy);
    }

    auto finishErr = [&](const std::string& errMsg) {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["phase"] = "error";
            self->state_["error"] = errMsg;
            self->state_["message"] = errMsg;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = errMsg; r["state"] = std::move(snap); return r;
    };

    const std::wstring apiUrl = L"https://api.github.com/repos/Cormor/SimRacingOverlay/releases/latest";
    HttpDownloadOptions opts;
    opts.userAgent = L"SimRacingOverlay-updater";
    opts.accept = L"application/vnd.github+json";
    opts.maxBytes = 2u * 1024u * 1024u;
    opts.timeoutMs = 30000;
    opts.cancelEvent = self->stopEv_;
    opts.allowUrl = AllowedUpdateUrl;

    auto apiRes = HttpDownloadHttps(apiUrl, opts);
    if (self->disposed_) return MakeUpdateDisposedResult();
    if (!apiRes.ok) return finishErr(apiRes.error);

    Json relJson;
    std::string apiText(reinterpret_cast<const char*>(apiRes.bytes.data()), apiRes.bytes.size());
    if (!JsonParser::parse(apiText, relJson) || !relJson.isObject() ||
        relJson.get("draft").asBool(true) || relJson.get("prerelease").asBool(true) ||
        !relJson.get("tag_name").isString() || !relJson.get("assets").isArray()) {
        return finishErr("GitHub Release 格式无效");
    }

    std::string tag = relJson.get("tag_name").asStr();
    std::string target = (!tag.empty() && tag[0] == 'v') ? tag.substr(1) : tag;
    if (!IsValidVersion(target)) return finishErr("版本号格式无效");

    bool available = CompareVersion(target, officialVer) > 0;
    Json releaseObj = Json::object();
    releaseObj["version"] = target;
    releaseObj["url"] = std::string("https://github.com/") + kRepo + "/releases/tag/" + tag;
    releaseObj["notes"] = "";
    releaseObj["githubNotes"] = relJson.get("body").asStr().substr(0, 20000);
    releaseObj["history"] = Json::array();
    releaseObj["versionHistory"] = Json::array();
    releaseObj["notesStatus"] = "unavailable";
    releaseObj["notesError"] = "此版本未提供跨版本更新日志";

    auto findAsset = [&](const std::string& name, std::string& outUrl, size_t& outSize) -> bool {
        int count = 0;
        const std::string expectedBdu = std::string("https://github.com/") + kRepo +
                                        "/releases/download/" + tag + "/" + UrlEncodeComponent(name);
        for (const auto& a : relJson.get("assets").a) {
            if (a.get("name").asStr() == name) {
                ++count;
                int64_t aid = a.get("id").asInt64(0);
                int64_t sz = a.get("size").asInt64(0);
                if (aid <= 0 || sz <= 0) return false;
                if (!a.get("browser_download_url").isString() ||
                    a.get("browser_download_url").s != expectedBdu) {
                    return false;
                }
                outUrl = "https://api.github.com/repos/Cormor/SimRacingOverlay/releases/assets/" + std::to_string(aid);
                outSize = static_cast<size_t>(sz);
            }
        }
        return count == 1;
    };

    std::string trustErr;
    bool verified = false;
    bool canSetup = false;
    bool canHotfix = false;
    std::map<std::string, ArtifactSpec> supported;
    std::vector<uint8_t> mfBytes, sigBytes;

    if (CompareVersion(target, curVer) < 0) {
        trustErr = "此发布版本早于已安装版本";
    } else {
        std::string mfUrl, sigUrl;
        size_t mfSize = 0, sigSize = 0;
        if (!findAsset("lixing-update-manifest.json", mfUrl, mfSize) ||
            !findAsset("lixing-update-manifest.sig", sigUrl, sigSize)) {
            trustErr = "Release 缺少签名更新清单";
        } else {
            HttpDownloadOptions mfOpts = opts;
            mfOpts.accept = L"application/octet-stream";
            mfOpts.maxBytes = kManifestMaxBytes;
            auto mfRes = HttpDownloadHttps(Utf8ToWide(mfUrl), mfOpts);
            mfOpts.maxBytes = 4096;
            auto sigRes = HttpDownloadHttps(Utf8ToWide(sigUrl), mfOpts);
            if (self->disposed_) return MakeUpdateDisposedResult();
            if (!mfRes.ok || !sigRes.ok) {
                trustErr = !mfRes.ok ? mfRes.error : sigRes.error;
            } else {
                Json manifest;
                if (VerifyManifestSignature(*self, mfRes.bytes, sigRes.bytes, target, manifest, trustErr) &&
                    RecordTrust(*self, target, mfRes.bytes, trustErr)) {
                    mfBytes = std::move(mfRes.bytes);
                    sigBytes = std::move(sigRes.bytes);
                    const std::string expectedSetupName = "SimRacingOverlay-" + target + "-Setup.exe";
                    const bool isInstalledApp = !GetSelfExeDir().empty() &&
                                                FileExists(GetSelfExeDir() + L"\\runtime\\installed-app.json");
                    ArtifactSpec foundSetup, foundPortable;
                    bool hasSetup = false, hasPortable = false;
                    for (const auto& entry : manifest.get("artifacts").a) {
                        std::string kind = entry.get("kind").asStr();
                        std::string name = entry.get("name").asStr();
                        std::string sha = entry.get("sha256").asStr();
                        size_t esz = static_cast<size_t>(entry.get("size").asInt64(0));
                        std::string aUrl; size_t aSize = 0;
                        if (!IsValidArtifactName(name) || !IsLowerHex64(sha) || !findAsset(name, aUrl, aSize) || aSize != esz) {
                            trustErr = "资产大小与签名清单不一致：" + name;
                            supported.clear();
                            hasSetup = hasPortable = false;
                            break;
                        }
                        if (kind == "setup") {
                            if (name != expectedSetupName || !EndsWithAsciiCI(name, ".exe") || esz > kSetupMaxBytes) {
                                trustErr = "安装文件不符合本应用约定";
                                supported.clear();
                                hasSetup = hasPortable = false;
                                break;
                            }
                            if (CompareVersion(target, curVer) > 0) {
                                foundSetup.kind = "setup"; foundSetup.name = name; foundSetup.url = aUrl;
                                foundSetup.sha256 = sha; foundSetup.size = esz;
                                hasSetup = true;
                            }
                        } else if (kind == "portable") {
                            if (EndsWithAsciiCI(name, ".exe") && CompareVersion(target, curVer) > 0 && esz <= kSetupMaxBytes) {
                                foundPortable.kind = "portable"; foundPortable.name = name; foundPortable.url = aUrl;
                                foundPortable.sha256 = sha; foundPortable.size = esz;
                                hasPortable = true;
                            }
                        } else if (kind == "hotfix" && available) {
                            std::string hk = entry.get("hotfixKind").asStr();
                            std::string bv = entry.get("baseVersion").asStr();
                            std::string mv = entry.get("moduleVersion").asStr();
                            bool baseOk = (bv.empty() || bv == curVer);
                            if ((hk == "algorithm" || hk == "wheel" || hk == "components") && baseOk) {
                                if (esz > kJsonPackMaxBytes) {
                                    trustErr = "热更新资产超过允许大小";
                                    supported.clear();
                                    hasSetup = hasPortable = false;
                                    break;
                                }
                                if (hk == "algorithm" && bv.empty()) {
                                    trustErr = "算法热更新缺少基础版本";
                                    supported.clear();
                                    hasSetup = hasPortable = false;
                                    break;
                                }
                                if (hk == "components" && (mv.empty() || !IsValidVersion(mv))) {
                                    trustErr = "组件热更新缺少组件版本";
                                    supported.clear();
                                    hasSetup = hasPortable = false;
                                    break;
                                }
                                ArtifactSpec sp;
                                sp.kind = "hotfix"; sp.hotfixKind = hk; sp.name = name; sp.url = aUrl;
                                sp.sha256 = sha; sp.size = esz; sp.baseVersion = bv;
                                sp.moduleVersion = mv;
                                supported["hotfix"] = std::move(sp);
                            }
                        }
                    }
                    if (trustErr.empty()) {
                        if (isInstalledApp) {
                            if (hasSetup) supported["setup"] = std::move(foundSetup);
                            else if (hasPortable) supported["setup"] = std::move(foundPortable);
                        } else {
                            if (hasPortable) supported["setup"] = std::move(foundPortable);
                            else if (hasSetup) supported["setup"] = std::move(foundSetup);
                        }
                    }
                    if (trustErr.empty()) {
                        verified = true;
                        canSetup = supported.count("setup") > 0;
                        canHotfix = supported.count("hotfix") > 0;
                        const auto& notesArr = manifest.get("releaseNotes");
                        if (notesArr.isArray()) {
                            std::set<std::string> seenVers;
                            std::vector<Json> sortedNotes;
                            bool notesValid = !notesArr.a.empty();
                            bool hasTargetNote = false;
                            std::string notesErr = notesArr.a.empty() ? "更新日志缺少目标版本说明" : "";
                            for (const auto& item : notesArr.a) {
                                if (!item.isObject()) { notesValid = false; notesErr = "更新日志格式无效"; break; }
                                std::string v = item.get("version").asStr();
                                if (!IsValidVersion(v) || !seenVers.insert(v).second || CompareVersion(v, target) > 0) {
                                    notesValid = false; notesErr = "更新日志内容无效"; break;
                                }
                                if (!item.get("notes").isString() || item.get("notes").s.size() > 20000) {
                                    notesValid = false; notesErr = "更新日志内容无效"; break;
                                }
                                const std::string& ns = item.get("notes").s;
                                bool hasNonSpace = false;
                                for (unsigned char ch : ns) { if (ch > 0x20) { hasNonSpace = true; break; } }
                                if (!hasNonSpace) { notesValid = false; notesErr = "更新日志内容无效"; break; }
                                if (CompareVersion(v, target) == 0) hasTargetNote = true;
                                Json cleanItem = Json::object();
                                cleanItem["version"] = v;
                                cleanItem["notes"] = ns;
                                sortedNotes.push_back(std::move(cleanItem));
                            }
                            if (notesValid && !hasTargetNote) {
                                notesValid = false;
                                notesErr = "更新日志缺少目标版本说明";
                            }
                            if (notesValid) {
                                std::sort(sortedNotes.begin(), sortedNotes.end(), [](const Json& a, const Json& b) {
                                    return CompareVersion(a.get("version").asStr(), b.get("version").asStr()) < 0;
                                });
                                Json hist = Json::array();
                                Json allHist = Json::array();
                                for (const auto& item : sortedNotes) {
                                    std::string v = item.get("version").asStr();
                                    std::string n = item.get("notes").asStr();
                                    if (v == target) releaseObj["notes"] = n;
                                    if (CompareVersion(v, curVer) > 0) hist.a.push_back(item);
                                    allHist.a.push_back(item);
                                }
                                std::reverse(allHist.a.begin(), allHist.a.end());
                                releaseObj["history"] = std::move(hist);
                                releaseObj["versionHistory"] = std::move(allHist);
                                releaseObj["notesStatus"] = "complete";
                                releaseObj["notesError"] = nullptr;
                            } else if (!notesErr.empty()) {
                                releaseObj["notesError"] = notesErr;
                            }
                        }
                    }
                }
            }
        }
    }

    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->lastCheckAt_ = NowMonotonicMs();
        if (verified) {
            self->hasTrusted_ = true;
            self->trustedVersion_ = target;
            self->trustedManifestBytes_ = std::move(mfBytes);
            self->trustedSigBytes_ = std::move(sigBytes);
            self->trustedArtifacts_ = std::move(supported);
        }
        self->state_["release"] = std::move(releaseObj);
        self->state_["available"] = available;
        self->state_["verified"] = verified;
        self->state_["canSetup"] = canSetup;
        self->state_["canHotfix"] = canHotfix;
        self->state_["checkedAt"] = WideToUtf8(FormatIsoUtcNow());
        if (!trustErr.empty()) {
            self->state_["phase"] = "error";
            self->state_["message"] = "发行清单验证失败：" + trustErr;
            self->state_["error"] = self->state_["message"];
        } else if (available) {
            self->state_["phase"] = "available";
            self->state_["message"] = "发现新版本 " + target;
            self->state_["error"] = nullptr;
        } else {
            self->state_["phase"] = "current";
            self->state_["message"] = "当前版本无需更新";
            self->state_["error"] = nullptr;
        }
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);

    Json r = Json::object();
    r["ok"] = trustErr.empty();
    if (!trustErr.empty()) r["error"] = snap.get("error");
    r["state"] = std::move(snap);
    return r;
}

Json UpdateService::download(const std::string& kind) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    if (kind != "setup" && kind != "hotfix") {
        return MakeErrWithSelf(self, "未知更新类型");
    }
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    ArtifactSpec spec;
    std::string targetVer;
    std::string curVer;
    std::wstring dataRootCopy;
    {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            if (!self->hasTrusted_ || !self->trustedArtifacts_.count(kind)) {
                Json r = Json::object(); r["ok"] = false; r["error"] = "此 Release 没有受信任、兼容的更新资产"; r["state"] = SnapshotLocked(*self); return r;
            }
            spec = self->trustedArtifacts_[kind];
            targetVer = self->trustedVersion_;
            curVer = self->currentVersion_;
            dataRootCopy = self->dataRoot_;
            self->pending_ = PendingItem{};
            if (kind == "setup") self->stagedSetup_ = PendingItem{};
            self->state_["phase"] = "downloading";
            self->state_["pending"] = nullptr;
            self->state_["receivedBytes"] = 0;
            self->state_["totalBytes"] = static_cast<int64_t>(spec.size);
            self->state_["error"] = nullptr;
            self->state_["message"] = std::string("正在下载") + (kind == "setup" ? "完整更新" : "热更新") + "…";
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
    }

    if (kind == "setup") {
        CleanupOldUpdatePkgs(dataRootCopy);
    }

    HttpDownloadOptions opts;
    opts.userAgent = L"SimRacingOverlay-updater";
    opts.accept = L"application/octet-stream";
    opts.maxBytes = spec.size;
    opts.timeoutMs = 30000;  // Idle/stall timeout (slow active downloads continue cleanly)
    opts.cancelEvent = self->stopEv_;
    opts.allowUrl = AllowedUpdateUrl;

    std::wstring pkgDir, setupFile;
    if (kind == "setup") {
        pkgDir = dataRootCopy + L"\\runtime\\updates\\pkg-" + Utf8ToWide(RandomHex(6));
        setupFile = pkgDir + L"\\" + Utf8ToWide(spec.name);
        opts.saveToFile = setupFile;
    }

    double lastNotify = 0;
    opts.onProgress = [self, &lastNotify, &spec](size_t rec, int64_t tot) {
        if (self->disposed_) return;
        double now = NowMonotonicMs();
        if (now - lastNotify < 150.0 && rec < spec.size) return;
        lastNotify = now;
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["receivedBytes"] = static_cast<int64_t>(rec);
            self->state_["totalBytes"] = (tot > 0) ? tot : static_cast<int64_t>(spec.size);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
    };

    auto res = HttpDownloadHttps(Utf8ToWide(spec.url), opts);
    auto finishFail = [&](const std::string& errMsg) {
        if (!pkgDir.empty()) RemoveDirRecursiveBestEffort(pkgDir);
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["phase"] = "error";
            self->state_["error"] = errMsg;
            self->state_["message"] = errMsg;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = errMsg; r["state"] = std::move(snap); return r;
    };

    if (self->disposed_) {
        if (!pkgDir.empty()) RemoveDirRecursiveBestEffort(pkgDir);
        return MakeUpdateDisposedResult();
    }

    if (!res.ok || res.sha256Hex != spec.sha256 || res.totalBytes != spec.size) {
        return finishFail(!res.ok ? res.error : "更新资产与签名清单不一致");
    }

    if (kind == "setup") {
        if (!EndsWithAsciiCI(spec.name, ".exe")) {
            return finishFail("安装文件不符合本应用约定");
        }
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->stagedSetup_.active = true;
            self->stagedSetup_.kind = "setup";
            self->stagedSetup_.source = "official";
            self->stagedSetup_.version = targetVer;
            self->stagedSetup_.setupFile = setupFile;
            self->stagedSetup_.spec = spec;
            Json p = Json::object();
            p["kind"] = "setup"; p["source"] = "official"; p["version"] = targetVer;
            p["files"] = Json::array({Json(spec.name)});
            p["name"] = "完整更新 " + targetVer;
            p["executable"] = true;
            self->state_["phase"] = "ready";
            self->state_["pending"] = std::move(p);
            self->state_["message"] = "完整更新已下载；安装前会保存编辑并退出，完整升级后恢复内置算法。";
            self->state_["error"] = nullptr;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
    }

    // Hotfix JSON validation (aligned with desktop-updates.js)
    std::string text(reinterpret_cast<const char*>(res.bytes.data()), res.bytes.size());
    Json payload;
    if (!JsonParser::parse(text, payload) || !payload.isObject()) {
        return finishFail("热更新包 JSON 无效");
    }

    std::string err;
    Json p = Json::object();
    if (spec.hotfixKind == "wheel") {
        if (!WheelStore::ValidateWheelPack(payload, err)) return finishFail(err);
        p["kind"] = "wheel";
        p["source"] = "official";
        p["version"] = nullptr;
        p["name"] = payload.get("name").asStr();
        p["files"] = Json::array({Json(payload.get("id").asStr() + ".json")});
        p["executable"] = false;
    } else if (spec.hotfixKind == "components") {
        if (!ComponentHost::InspectPackage(payload, err)) return finishFail(err);
        if (spec.moduleVersion.empty() || !IsValidVersion(spec.moduleVersion) ||
            payload.get("version").asStr() != spec.moduleVersion) {
            return finishFail("组件热更新版本与签名清单不一致");
        }
        p["kind"] = "components";
        p["source"] = "official";
        p["version"] = payload.get("version").asStr();
        p["name"] = "组件包 " + payload.get("id").asStr() + " " + payload.get("version").asStr();
        p["files"] = payload.get("entries");
        p["definitions"] = payload.get("definitions");
        p["executable"] = true;
    } else {
        if (payload.get("schema").asInt(0) != 1 || payload.get("kind").asStr() != "simracingoverlay-hotfix" ||
            payload.get("version").asStr() != targetVer || payload.get("baseVersion").asStr() != curVer ||
            !payload.get("files").isObject() || payload.get("files").o.empty()) {
            return finishFail("热更新包与当前版本或签名清单不匹配");
        }
        const auto& allowed = AlgorithmFileNames();
        Json fArr = Json::array();
        for (const auto& kv : payload.get("files").o) {
            if (std::find(allowed.begin(), allowed.end(), kv.first) == allowed.end()) {
                return finishFail("此文件需要完整更新，无法热更新：" + kv.first);
            }
            if (!kv.second.isString() || kv.second.s.size() > 2u * 1024u * 1024u) {
                return finishFail("算法模块内容或大小无效：" + kv.first);
            }
            std::string syntaxErr;
            if (!ValidateBasicJsSyntax(kv.second.s, syntaxErr)) {
                return finishFail("算法语法无效：" + kv.first + "：" + syntaxErr);
            }
            fArr.a.push_back(kv.first);
        }
        p["kind"] = "hotfix";
        p["source"] = "official";
        p["version"] = targetVer;
        p["name"] = "热更新 " + targetVer;
        p["files"] = std::move(fArr);
        p["executable"] = true;
    }

    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->pending_.active = true;
        self->pending_.kind = p.get("kind").asStr();
        self->pending_.source = "official";
        self->pending_.version = targetVer;
        self->pending_.data = std::move(payload);
        self->pending_.rawBytes = std::move(res.bytes);
        self->pending_.spec = spec;
        self->state_["phase"] = "ready";
        self->state_["pending"] = std::move(p);
        self->state_["message"] = "热更新已下载并验证，点击应用即可生效。";
        self->state_["error"] = nullptr;
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);
    Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
}

Json UpdateService::inspectLocal(const std::wstring& filePath) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    std::string curVer;
    {
        WinGuard lk(self->mu_);
        curVer = self->currentVersion_;
    }

    auto fail = [&](const std::string& e) {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->pending_ = PendingItem{};
            self->state_["pending"] = nullptr;
            self->state_["phase"] = "error"; self->state_["error"] = e; self->state_["message"] = e;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = e; r["state"] = std::move(snap); return r;
    };

    if (!EndsWithWideCI(filePath, L".json")) return fail("请选择本地 JSON 文件");
    if (!IsPlainPathNoReparse(filePath) || !FileExists(filePath)) return fail("无法读取本地 JSON 文件");
    std::string text;
    if (!ReadFileText(filePath, text, kJsonPackMaxBytes)) return fail("本地包必须为不超过 12 MiB 的 JSON 文件");
    Json data;
    if (!JsonParser::parse(text, data) || !data.isObject()) return fail("JSON 格式无效");

    std::string kind = data.get("kind").asStr();
    std::string err, message;
    Json p = Json::object();
    std::string pendingKind;
    if (kind == "simracingoverlay-components") {
        if (!ComponentHost::InspectPackage(data, err)) return fail(err);
        pendingKind = "components";
        p["kind"] = "components"; p["source"] = "local"; p["version"] = data.get("version").asStr();
        p["name"] = "组件包 " + data.get("id").asStr() + " " + data.get("version").asStr();
        p["files"] = data.get("entries");
        p["definitions"] = data.get("definitions");
        p["executable"] = true;
        message = "组件包已读取；包内含可执行代码，应用后才安装并刷新。";
    } else if (kind == "simracingoverlay-hotfix") {
        if (data.get("schema").asInt(0) != 1 || !IsValidVersion(data.get("version").asStr()) ||
            data.get("baseVersion").asStr() != curVer || !data.get("files").isObject() ||
            data.get("files").o.empty()) {
            return fail("此算法包版本不匹配或格式无效");
        }
        const auto& allowed = AlgorithmFileNames();
        Json fArr = Json::array();
        for (const auto& kv : data.get("files").o) {
            if (std::find(allowed.begin(), allowed.end(), kv.first) == allowed.end()) {
                return fail("此文件需要完整更新，无法热更新：" + kv.first);
            }
            if (!kv.second.isString() || kv.second.s.size() > 2u * 1024u * 1024u) {
                return fail("算法模块内容或大小无效：" + kv.first);
            }
            std::string syntaxErr;
            if (!ValidateBasicJsSyntax(kv.second.s, syntaxErr)) {
                return fail("算法语法无效：" + kv.first + "：" + syntaxErr);
            }
            fArr.a.push_back(kv.first);
        }
        pendingKind = "hotfix";
        p["kind"] = "hotfix"; p["source"] = "local"; p["version"] = data.get("version").asStr();
        p["name"] = "算法 " + data.get("version").asStr();
        p["files"] = std::move(fArr);
        p["executable"] = true;
        message = "算法包已读取；应用后会刷新叠加层。算法包包含可执行代码，仅应用你信任的来源。";
    } else {
        if (!WheelStore::ValidateWheelPack(data, err)) return fail(err);
        pendingKind = "wheel";
        p["kind"] = "wheel"; p["source"] = "local"; p["version"] = nullptr;
        p["name"] = data.get("name").asStr();
        p["files"] = Json::array({Json(data.get("id").asStr() + ".json")});
        p["executable"] = false;
        message = "盘面已读取；应用后可在盘面设置中选择";
    }

    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->pending_ = PendingItem{};
        self->pending_.active = true;
        self->pending_.kind = pendingKind;
        self->pending_.source = "local";
        self->pending_.data = std::move(data);
        self->state_["phase"] = "ready";
        self->state_["pending"] = std::move(p);
        self->state_["error"] = nullptr;
        self->state_["message"] = message;
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);
    Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
}

Json UpdateService::applyPending(
    const std::function<bool()>& beforeApply,
    const std::function<bool(const std::string& expectedRev, std::string& err)>& reloadHud,
    const std::function<Json(const Json& sel, const std::vector<Json>& packs)>& validateCompSel) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    PendingItem selected;
    bool hasTrustedCopy = false;
    std::string trustedVerCopy;
    std::vector<uint8_t> mfBytesCopy;
    std::vector<uint8_t> sigBytesCopy;
    std::string curVer;
    std::wstring appRootCopy;
    std::wstring dataRootCopy;
    ComponentHost* compHostCopy = nullptr;
    WheelStore* wheelStoreCopy = nullptr;
    {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            if (!self->pending_.active) {
                Json r = Json::object(); r["ok"] = false; r["error"] = "请先下载热更新或导入本地包"; r["state"] = SnapshotLocked(*self); return r;
            }
            selected = self->pending_;
            hasTrustedCopy = self->hasTrusted_;
            trustedVerCopy = self->trustedVersion_;
            mfBytesCopy = self->trustedManifestBytes_;
            sigBytesCopy = self->trustedSigBytes_;
            curVer = self->currentVersion_;
            appRootCopy = self->appRoot_;
            dataRootCopy = self->dataRoot_;
            compHostCopy = self->compHost_;
            wheelStoreCopy = self->wheelStore_;
            self->state_["phase"] = "applying"; self->state_["error"] = nullptr; self->state_["message"] = "正在保存编辑并应用…";
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
    }

    auto failApply = [&](const std::string& e) {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["phase"] = "error"; self->state_["error"] = e; self->state_["message"] = e;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = e; r["state"] = std::move(snap); return r;
    };

    if (beforeApply && !beforeApply()) {
        return failApply("当前编辑尚未保存；完成编辑后重试");
    }
    if (self->disposed_) return MakeUpdateDisposedResult();

    // Re-verify manifest signature, trust anchor, and SHA-256 of official hotfix payload before applying
    if (selected.source == "official") {
        if (!hasTrustedCopy || selected.version != trustedVerCopy) {
            return failApply("更新已失效，请重新检查和下载");
        }
        Json mfCheck;
        std::string verifyErr;
        if (!VerifyManifestSignature(*self, mfBytesCopy, sigBytesCopy, trustedVerCopy, mfCheck, verifyErr) ||
            !RecordTrust(*self, trustedVerCopy, mfBytesCopy, verifyErr)) {
            return failApply(verifyErr);
        }
        uint8_t digest[32]{};
        std::string hex;
        if (selected.rawBytes.size() != selected.spec.size ||
            !Sha256Bytes(selected.rawBytes.data(), selected.rawBytes.size(), digest, &hex) ||
            hex != selected.spec.sha256) {
            return failApply("热更新资产已变化，请重新下载");
        }
    }

    std::string err, expectedRev;
    Json prevCompSnap;
    bool isComp = (selected.kind == "components");
    bool isHotfix = (selected.kind == "hotfix");

    if (isComp && compHostCopy) {
        prevCompSnap = compHostCopy->readSnapshot(err);
        if (err.empty()) {
            Json next = compHostCopy->stageActivate(selected.data, selected.source, validateCompSel, err);
            if (err.empty()) expectedRev = next.get("revision").asStr();
        }
    } else if (!isHotfix && wheelStoreCopy) {
        Json imp = wheelStoreCopy->importLocal(selected.data, selected.source);
        if (!imp.get("ok").asBool(false)) err = imp.get("error").asStr("盘面导入失败");
    } else if (isHotfix) {
        Json active = (selected.source == "local") ? ReadActiveModules(*self) : Json(nullptr);
        Json all = Json::object();
        const auto& filesObj = selected.data.get("files");
        for (const auto& name : AlgorithmFileNames()) {
            if (filesObj.has(name)) {
                all[name] = filesObj.get(name).asStr();
            } else {
                std::wstring srcPath = active.isObject()
                    ? (dataRootCopy + L"\\assets\\modules\\" + Utf8ToWide(active.get("generation").asStr()) + L"\\" + Utf8ToWide(name))
                    : (appRootCopy + L"\\" + Utf8ToWide(name));
                std::string code;
                if (!ReadFileText(srcPath, code, 2u * 1024u * 1024u)) { err = "读取基线算法失败：" + name; break; }
                all[name] = std::move(code);
            }
        }
        if (err.empty()) {
            std::string gen = Sha256Hex(all.dump());
            std::wstring genDir = dataRootCopy + L"\\assets\\modules\\" + Utf8ToWide(gen);
            for (const auto& kv : all.o) {
                std::wstring fp = genDir + L"\\" + Utf8ToWide(kv.first);
                if (FileExists(fp)) {
                    if (!IsPlainPathNoReparse(fp)) {
                        err = "算法路径不能通过链接：" + kv.first;
                        break;
                    }
                    std::string existing;
                    if (!ReadFileText(fp, existing, 2u * 1024u * 1024u) || existing != kv.second.asStr()) {
                        err = "算法代际内容发生变化：" + kv.first;
                        break;
                    }
                } else if (!WriteTextAtomic(fp, kv.second.asStr(), true)) {
                    err = "写入算法模块失败：" + kv.first;
                    break;
                }
            }
            if (err.empty()) {
                Json fList = Json::array();
                for (const auto& kv : filesObj.o) fList.a.push_back(kv.first);
                Json act = Json::object();
                act["schema"] = (selected.source == "official") ? 2 : 1;
                act["baseVersion"] = curVer;
                act["version"] = selected.data.get("version").asStr();
                act["source"] = selected.source;
                act["generation"] = gen;
                act["files"] = std::move(fList);
                if (!WriteTextAtomic(dataRootCopy + L"\\assets\\modules\\active.json", act.dump(2) + "\n", true)) {
                    err = "保存活动算法配置失败";
                }
            }
        }
    }

    if (!err.empty()) return failApply(err);

    if (reloadHud && !reloadHud(expectedRev, err)) {
        if (isComp && compHostCopy) {
            std::string rerr;
            bool restored = compHostCopy->restoreSnapshot(prevCompSnap, expectedRev, rerr);
            std::string reloadErr;
            bool reloaded = restored && reloadHud(prevCompSnap.get("revision").asStr(), reloadErr);
            if (!restored || !reloaded) {
                std::string detail = !restored
                    ? (rerr.empty() ? "无法写回原组件配置" : rerr)
                    : (reloadErr.empty() ? "重新载入失败" : reloadErr);
                err = "组件包未通过运行加载：" + err + "；恢复原组合未完成：" + detail;
            } else {
                err = "组件包未通过运行加载，已恢复原组合：" + err;
            }
        }
        return failApply(err);
    }

    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->pending_ = PendingItem{};
        self->state_["pending"] = nullptr;
        self->state_["phase"] = "idle";
        self->state_["error"] = nullptr;
        self->state_["result"] = isComp ? "components-applied" : isHotfix ? "algorithms-applied" : "wheel-applied";
        self->state_["message"] = isComp ? "组件包已应用，可在组件设置中选择新增定义。"
                                : isHotfix ? "算法模块已应用。"
                                           : "盘面已应用，可在盘面设置中选择。";
        if (self->hasTrusted_ && IsValidVersion(self->trustedVersion_)) {
            Json preSnap = SnapshotLocked(*self);
            std::string offVer = preSnap.get("officialVersion").asStr(self->currentVersion_);
            self->state_["available"] = CompareVersion(self->trustedVersion_, offVer) > 0;
        }
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);
    Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
}

Json UpdateService::clearModules(
    const std::function<bool()>& beforeApply,
    const std::function<bool(const std::string& expectedRev, std::string& err)>& reloadHud) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    std::wstring dataRootCopy;
    ComponentHost* compHostCopy = nullptr;
    {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            dataRootCopy = self->dataRoot_;
            compHostCopy = self->compHost_;
            self->state_["phase"] = "applying";
            self->state_["error"] = nullptr;
            self->state_["message"] = "正在恢复默认算法与组件…";
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
    }

    auto failClear = [&](const std::string& e) {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["phase"] = "error";
            self->state_["error"] = e;
            self->state_["message"] = e;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = e; r["state"] = std::move(snap); return r;
    };

    if (beforeApply && !beforeApply()) {
        return failClear("当前编辑尚未保存；完成编辑后重试");
    }
    if (self->disposed_) return MakeUpdateDisposedResult();

    std::string err, rev;
    if (compHostCopy) {
        Json b = compHostCopy->restoreBaseline(err);
        if (!err.empty()) return failClear(err);
        rev = b.get("revision").asStr();
    }
    std::wstring activeMod = dataRootCopy + L"\\assets\\modules\\active.json";
    if (!IsPlainPathNoReparse(activeMod)) {
        return failClear("活动算法路径不能通过链接");
    }
    if (!DeleteFileW(activeMod.c_str())) {
        DWORD gle = GetLastError();
        if (gle != ERROR_FILE_NOT_FOUND && gle != ERROR_PATH_NOT_FOUND) {
            return failClear("无法删除活动算法配置");
        }
    }
    if (reloadHud && !reloadHud(rev, err)) {
        return failClear(err.empty() ? "刷新叠加层失败" : err);
    }

    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->state_["phase"] = "idle";
        self->state_["result"] = "defaults-restored";
        self->state_["message"] = "已恢复默认算法与组件，本地包文件保留。";
        self->state_["error"] = nullptr;
        if (self->hasTrusted_ && IsValidVersion(self->trustedVersion_)) {
            self->state_["available"] = CompareVersion(self->trustedVersion_, self->currentVersion_) > 0;
        }
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);
    Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
}

Json UpdateService::install(const std::function<bool()>& beforeApply,
                            const std::function<void()>& requestExitForUpdate) {
    auto self = impl_;
    UpdateOpGuard opGuard(self);
    if (!opGuard.entered) return MakeUpdateDisposedResult();
    bool expected = false;
    if (!self->busy_.compare_exchange_strong(expected, true)) {
        return MakeErrWithSelf(self, "另一项更新操作正在进行");
    }
    struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{self->busy_};

    PendingItem setup;
    std::vector<uint8_t> mfBytes, sigBytes;
    std::string trustedVer;
    std::wstring appRootCopy, dataRootCopy;
    {
        WinGuard lk(self->mu_);
        if (!self->stagedSetup_.active || !self->hasTrusted_) {
            Json r = Json::object(); r["ok"] = false; r["error"] = "请先下载完整更新"; r["state"] = SnapshotLocked(*self); return r;
        }
        setup = self->stagedSetup_;
        mfBytes = self->trustedManifestBytes_;
        sigBytes = self->trustedSigBytes_;
        trustedVer = self->trustedVersion_;
        appRootCopy = self->appRoot_;
        dataRootCopy = self->dataRoot_;
    }

    auto failInstall = [&](const std::string& e, const Json* installObj) {
        Json snap; StateCb cb;
        {
            WinGuard lk(self->mu_);
            self->state_["phase"] = "error";
            self->state_["error"] = e;
            self->state_["message"] = e;
            if (installObj) self->state_["installation"] = *installObj;
            snap = SnapshotLocked(*self);
            TakePublishLocked(*self, snap, cb);
        }
        PublishState(snap, cb);
        Json r = Json::object(); r["ok"] = false; r["error"] = e; r["state"] = std::move(snap); return r;
    };

    if (beforeApply && !beforeApply()) {
        return failInstall("当前编辑尚未保存；完成编辑后重试", nullptr);
    }
    if (self->disposed_) return MakeUpdateDisposedResult();

    if (!EndsWithAsciiCI(setup.spec.name, ".exe")) {
        return failInstall("安装文件不符合本应用约定", nullptr);
    }

    // Re-verify manifest signature, trust anchor, and SHA-256 of staged setup file before executing
    Json mfCheck;
    std::string verifyErr;
    if (!VerifyManifestSignature(*self, mfBytes, sigBytes, trustedVer, mfCheck, verifyErr) ||
        !RecordTrust(*self, trustedVer, mfBytes, verifyErr)) {
        return failInstall(verifyErr, nullptr);
    }
    std::vector<uint8_t> bytes;
    uint8_t d[32]{};
    std::string hex;
    if (!IsPlainPathNoReparse(setup.setupFile) || !ReadFileBytes(setup.setupFile, bytes, kSetupMaxBytes) ||
        bytes.size() != setup.spec.size || !Sha256Bytes(bytes.data(), bytes.size(), d, &hex) ||
        hex != setup.spec.sha256) {
        return failInstall("更新资产已变化，请重新下载", nullptr);
    }

    const std::string attemptId = RandomHex(16);
    const std::string lowerName = ToLowerAscii(setup.spec.name);
    const bool isSetupInstaller = (setup.spec.kind == "setup") || (lowerName.find("setup") != std::string::npos);
    const std::wstring selfExe = GetSelfExePath();
    const std::wstring selfDir = GetSelfExeDir();
    const bool isInstalledApp = !selfDir.empty() && FileExists(selfDir + L"\\runtime\\installed-app.json");

    // Pre-flight writability probe for portable single-file self-replace (avoid exiting into a read-only folder failure)
    if (!isSetupInstaller && !selfDir.empty()) {
        std::wstring probe = selfDir + L"\\.sro-update-probe-" + Utf8ToWide(RandomHex(6)) + L".tmp";
        HANDLE hp = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (hp == INVALID_HANDLE_VALUE) {
            return failInstall("当前程序所在目录无写入权限（例如 Program Files），请将单文件移至可写目录后再更新，或手动替换。", nullptr);
        }
        CloseHandle(hp);
    }

    const std::wstring receiptBase = !dataRootCopy.empty() ? dataRootCopy : appRootCopy;
    const std::wstring receiptFile = receiptBase + L"\\runtime\\updates\\install-state.json";

    Json receipt = Json::object();
    receipt["schema"] = 1;
    receipt["attemptId"] = attemptId;
    receipt["version"] = setup.version;
    receipt["phase"] = isSetupInstaller ? "preparing" : "restarting";
    receipt["message"] = isSetupInstaller ? "正在准备更新；完成后将自动重启。" : "正在应用更新并自动重启…";
    receipt["updatedAt"] = WideToUtf8(FormatIsoUtcNow());
    WriteTextAtomic(receiptFile, receipt.dump(2) + "\n", false);

    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd;
    DWORD createFlags = CREATE_NO_WINDOW;
    if (isSetupInstaller) {
        if (isInstalledApp) {
            cmd = L"\"" + setup.setupFile + L"\" --quiet --update --root \"" + selfDir +
                  L"\" --restart --attempt-id " + Utf8ToWide(attemptId);
        } else {
            // Portable user downloaded a Setup.exe fallback -> launch interactive installer wizard
            si.wShowWindow = SW_SHOWNORMAL;
            createFlags = 0;
            cmd = L"\"" + setup.setupFile + L"\"";
        }
    } else {
        // Direct native --self-replace handoff with explicit receipt path for failure reporting
        cmd = L"\"" + setup.setupFile + L"\" --self-replace " + std::to_wstring(GetCurrentProcessId()) +
              L" \"" + selfExe + L"\" --receipt \"" + receiptFile + L"\"";
    }
    if (!CreateProcessW(setup.setupFile.c_str(), cmd.data(), nullptr, nullptr, FALSE, createFlags, nullptr, nullptr, &si, &pi)) {
        receipt["phase"] = "error";
        receipt["message"] = "无法启动更新安装程序";
        receipt["updatedAt"] = WideToUtf8(FormatIsoUtcNow());
        WriteTextAtomic(receiptFile, receipt.dump(2) + "\n", true);
        Json instSt = BuildInstallStateJson(receipt);
        return failInstall("无法启动更新安装程序", &instSt);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    // Publish installing state BEFORE requesting process exit so manager UI sees the transition
    Json snap; StateCb cb;
    {
        WinGuard lk(self->mu_);
        self->state_["phase"] = "installing";
        self->state_["installation"] = BuildInstallStateJson(receipt);
        self->state_["message"] = receipt.get("message").asStr();
        self->state_["error"] = nullptr;
        snap = SnapshotLocked(*self);
        TakePublishLocked(*self, snap, cb);
    }
    PublishState(snap, cb);
    if (requestExitForUpdate) requestExitForUpdate();

    Json r = Json::object(); r["ok"] = true; r["state"] = std::move(snap); return r;
}

std::string UpdateService::releaseUrl() const {
    auto self = impl_;
    if (!self) return {};
    WinGuard lk(self->mu_);
    return self->state_.get("release").get("url").asStr();
}

// ============================================================================
// 4. VrManager
// ============================================================================

Json VrManager::NormalizeVr(const Json& input) {
    Json out = Json::object();
    std::string mode = input.get("mode").asStr("off");
    if (mode != "off" && mode != "openxr" && mode != "steamvr") mode = "off";
    std::string tracking = input.get("tracking").asStr("head");
    if (tracking != "head" && tracking != "fixed") tracking = "head";
    auto fnum = [&](const char* k, double def) {
        const auto& v = input.get(k);
        if (!v.isNumber() || !std::isfinite(v.n)) return def;
        float f = static_cast<float>(v.n);
        return std::isfinite(f) ? v.n : def;
    };
    double w = fnum("width", 0.55);
    if (static_cast<float>(w) <= 0.0f) w = 0.55;
    out["mode"] = mode;
    out["tracking"] = tracking;
    out["width"] = w;
    out["x"] = fnum("x", 0.0);
    out["y"] = fnum("y", -0.35);
    out["distance"] = fnum("distance", 1.15);
    out["yaw"] = input.get("yaw").isNumber() && std::isfinite(input.get("yaw").n) ? input.get("yaw").n : 0.0;
    out["pitch"] = input.get("pitch").isNumber() && std::isfinite(input.get("pitch").n) ? input.get("pitch").n : 0.0;
    out["roll"] = input.get("roll").isNumber() && std::isfinite(input.get("roll").n) ? input.get("roll").n : 0.0;
    return out;
}

bool VrManager::ValidVrPlacement(const Json& input) {
    if (!input.isObject()) return false;
    std::string t = input.get("tracking").asStr();
    if (t != "head" && t != "fixed") return false;
    auto okF = [&](const char* k, bool positive) {
        const auto& v = input.get(k);
        if (!v.isNumber() || !std::isfinite(v.n)) return false;
        float f = static_cast<float>(v.n);
        return std::isfinite(f) && (!positive || f > 0.0f);
    };
    return okF("width", true) && okF("x", false) && okF("y", false) && okF("distance", false) &&
           input.get("yaw").isNumber() && std::isfinite(input.get("yaw").n) &&
           input.get("pitch").isNumber() && std::isfinite(input.get("pitch").n) &&
           input.get("roll").isNumber() && std::isfinite(input.get("roll").n);
}

namespace {
bool IsAllowedVrPhase(const std::string& line) {
    return line == "openxr-ready" || line == "openxr-active" || line == "openxr-legacy" ||
           line == "steam-ready" || line == "steam-submitted" ||
           line == "steam-unavailable" || line == "steam-create-failed" ||
           line == "steam-device-failed" || line == "steam-texture-failed";
}

bool IsActiveVrConsumerPhase(const std::string& line) {
    return line == "openxr-active" || line == "openxr-legacy" ||
           line == "steam-ready" || line == "steam-submitted";
}
}  // namespace

void VrManager::syncStableOpenXrLocked() {
    std::wstring srcJson = appRoot_ + L"\\runtime\\SimRacingOpenXR.json";
    std::wstring srcDll = appRoot_ + L"\\runtime\\SimRacingOpenXR.dll";
    if (!FileExists(srcJson) || !FileExists(srcDll) || openXrStableDir_.empty()) return;
    EnsureDir(openXrStableDir_);

    // Best-effort cleanup of prior hot-swapped *.old.* DLLs from previous sessions
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((openXrStableDir_ + L"\\SimRacingOpenXR.dll.old.*").c_str(), &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                DeleteFileW((openXrStableDir_ + L"\\" + fd.cFileName).c_str());
            }
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }

    auto syncFile = [&](const std::wstring& src, const std::wstring& dst, bool allowRenameHotSwap) {
        std::vector<uint8_t> srcBytes;
        if (!ReadFileBytes(src, srcBytes, 16u * 1024u * 1024u)) return;
        std::vector<uint8_t> dstBytes;
        if (FileExists(dst) && ReadFileBytes(dst, dstBytes, 16u * 1024u * 1024u) && dstBytes == srcBytes) {
            return;  // Identical content: never touch a potentially loaded OpenXR layer DLL
        }
        if (WriteFileAtomic(dst, srcBytes.data(), srcBytes.size(), false)) return;
        if (allowRenameHotSwap && FileExists(dst)) {
            std::wstring oldPath = dst + L".old." + std::to_wstring(GetCurrentProcessId());
            if (MoveFileExW(dst.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                WriteFileAtomic(dst, srcBytes.data(), srcBytes.size(), false);
            }
        }
    };

    syncFile(srcDll, openXrDllPath_, true);
    syncFile(srcJson, manifestPath_, false);
}

void VrManager::cleanupStaleOpenXrRegistry() {
    if (testMode_) return;
    constexpr wchar_t kKey[] = L"Software\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS) {
        return;
    }
    std::vector<std::wstring> toDelete;
    DWORD idx = 0;
    wchar_t nameBuf[1024];
    std::wstring stableLower = ToLowerWide(manifestPath_);
    while (true) {
        DWORD nameLen = ARRAYSIZE(nameBuf);
        LONG rc = RegEnumValueW(hKey, idx++, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;
        std::wstring valName(nameBuf, nameLen);
        std::wstring low = ToLowerWide(valName);
        if (!EndsWithWideCI(low, L"\\simracingopenxr.json")) continue;
        if (low == stableLower) continue;
        bool isLegacyAppHash = (low.find(L"\\simracingoverlay\\app\\") != std::wstring::npos);
        if (isLegacyAppHash || !FileExists(valName)) {
            toDelete.push_back(valName);
        }
    }
    for (const auto& dead : toDelete) {
        RegDeleteValueW(hKey, dead.c_str());
    }
    RegCloseKey(hKey);
}

void VrManager::init(const std::wstring& appRoot, ChangedCb onChanged, HANDLE jobObject, bool testMode) {
    WinGuard lk(mu_);
    appRoot_ = appRoot;
    jobObject_ = jobObject;
    testMode_ = testMode;
    std::wstring localApp = GetLocalAppDataDir();
    if (!testMode && !localApp.empty()) {
        openXrStableDir_ = localApp + L"\\Lixing\\SimRacingOverlay\\openxr";
    } else {
        openXrStableDir_ = appRoot + L"\\openxr";
    }
    manifestPath_ = openXrStableDir_ + L"\\SimRacingOpenXR.json";
    openXrDllPath_ = openXrStableDir_ + L"\\SimRacingOpenXR.dll";
    syncStableOpenXrLocked();
    if (!FileExists(manifestPath_) || !FileExists(openXrDllPath_)) {
        manifestPath_ = appRoot + L"\\runtime\\SimRacingOpenXR.json";
        openXrDllPath_ = appRoot + L"\\runtime\\SimRacingOpenXR.dll";
    }
    cleanupStaleOpenXrRegistry();
    onChanged_ = std::move(onChanged);
    wanted_ = NormalizeVr(Json::object());
    key_ = 1;
    BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&anchorRequest_), sizeof(anchorRequest_), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (anchorRequest_ == 0) anchorRequest_ = 1;
    frameEv_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stopWriterEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    writerThread_ = StartWinThread([this] { writerLoop(); });
}

bool VrManager::isInstalled() const {
    return FileExists(manifestPath_) && FileExists(openXrDllPath_);
}

void VrManager::joinAndCloseChild(HANDLE hProc, HANDLE hStdoutTh, HANDLE hStdin) {
    if (hStdin) CloseHandle(hStdin);
    if (hProc) {
        if (WaitForSingleObject(hProc, 500) == WAIT_TIMEOUT) {
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 1000);
        }
        CloseHandle(hProc);
    }
    if (hStdoutTh) {
        WaitForSingleObject(hStdoutTh, 1500);
        CloseHandle(hStdoutTh);
    }
}

void VrManager::dispose() {
    HANDLE wTh = nullptr;
    HANDLE hProc = nullptr, hOutTh = nullptr, hIn = nullptr;
    {
        WinGuard lk(mu_);
        disposed_ = true;
        reconcileNeeded_ = false;
        if (stopWriterEv_) SetEvent(stopWriterEv_);
        if (frameEv_) SetEvent(frameEv_);
        stopChildLocked(false, hProc, hOutTh, hIn);
        wTh = writerThread_;
        writerThread_ = nullptr;
    }
    joinAndCloseChild(hProc, hOutTh, hIn);
    if (wTh) {
        WaitForSingleObject(wTh, 4000);
        CloseHandle(wTh);
    }
    if (frameEv_) { CloseHandle(frameEv_); frameEv_ = nullptr; }
    if (stopWriterEv_) { CloseHandle(stopWriterEv_); stopWriterEv_ = nullptr; }
}

void VrManager::stopChildLocked(bool switching, HANDLE& outProc, HANDLE& outStdoutTh, HANDLE& outStdin) {
    closing_ = switching;
    consumerActive_ = false;
    hasLastHeader_ = false;
    pendingSend_ = false;
    pendingEpoch_ = 0;
    pendingPixels_.clear();
    retryAtMs_ = 0;
    outStdin = hStdinWrite_;
    hStdinWrite_ = nullptr;
    outProc = hProcess_;
    hProcess_ = nullptr;
    outStdoutTh = stdoutThread_;
    stdoutThread_ = nullptr;
    activeMode_.clear();
}

void VrManager::stdoutReaderLoop(HANDLE hRead, uint64_t gen) {
    std::string buf;
    char tmp[512];
    DWORD got = 0;
    while (ReadFile(hRead, tmp, sizeof(tmp), &got, nullptr) && got > 0) {
        buf.append(tmp, got);
        if (buf.size() > 8192) buf.erase(0, buf.size() - 1024);
        size_t nl = 0;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!IsAllowedVrPhase(line)) continue;
            bool notify = false;
            ChangedCb cb;
            {
                WinGuard lk(mu_);
                if (!disposed_ && childGen_ == gen && !closing_) {
                    const bool nextConsumer = IsActiveVrConsumerPhase(line);
                    const bool consumerChanged = (nextConsumer != consumerActive_);
                    if (line != phase_ || consumerChanged) {
                        phase_ = line;
                        if (consumerActive_ && !nextConsumer) {
                            hasLastHeader_ = false;
                            pendingSend_ = false;
                            pendingEpoch_ = 0;
                            pendingPixels_.clear();
                            ++key_;
                        }
                        consumerActive_ = nextConsumer;
                        notify = true;
                        cb = onChanged_;
                    }
                }
            }
            if (notify && cb) cb();
        }
    }
    CloseHandle(hRead);

    // Handle unexpected child exit -> schedule clean reconnect
    ChangedCb cb;
    bool notify = false;
    {
        WinGuard lk(mu_);
        if (!disposed_ && childGen_ == gen && !closing_ && wanted_.get("mode").asStr() != "off") {
            phase_ = "host-failed";
            consumerActive_ = false;
            hasLastHeader_ = false;
            pendingSend_ = false;
            pendingEpoch_ = 0;
            pendingPixels_.clear();
            ++key_;
            retryAtMs_ = GetTickCount64() + 1800;
            if (frameEv_) SetEvent(frameEv_);
            cb = onChanged_;
            notify = true;
        }
    }
    if (notify && cb) cb();
}

void VrManager::launchLocked() {
    closing_ = false;
    if (disposed_ || hProcess_ || wanted_.get("mode").asStr() == "off") return;
    if (!isInstalled()) { phase_ = "missing"; return; }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE stdinR = nullptr, stdinW = nullptr, stdoutR = nullptr, stdoutW = nullptr;
    if (!CreatePipe(&stdinR, &stdinW, &sa, 0) || !CreatePipe(&stdoutR, &stdoutW, &sa, 0)) {
        if (stdinR) CloseHandle(stdinR);
        if (stdinW) CloseHandle(stdinW);
        if (stdoutR) CloseHandle(stdoutR);
        if (stdoutW) CloseHandle(stdoutW);
        closing_ = false;
        phase_ = "host-failed";
        retryAtMs_ = GetTickCount64() + 1800;
        if (frameEv_) SetEvent(frameEv_);
        return;
    }
    SetHandleInformation(stdinW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdoutR, HANDLE_FLAG_INHERIT, 0);

    HANDLE nulErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    siEx.StartupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    siEx.StartupInfo.wShowWindow = SW_HIDE;
    siEx.StartupInfo.hStdInput = stdinR;
    siEx.StartupInfo.hStdOutput = stdoutW;
    siEx.StartupInfo.hStdError = (nulErr != INVALID_HANDLE_VALUE) ? nulErr : stdoutW;

    HANDLE inheritList[3]{};
    DWORD inheritCount = 0;
    inheritList[inheritCount++] = stdinR;
    inheritList[inheritCount++] = stdoutW;
    if (nulErr != INVALID_HANDLE_VALUE) inheritList[inheritCount++] = nulErr;

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<uint8_t> attrBuf(attrSize);
    bool hasAttrList = false;
    if (attrSize > 0) {
        siEx.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
        if (InitializeProcThreadAttributeList(siEx.lpAttributeList, 1, 0, &attrSize) &&
            UpdateProcThreadAttribute(siEx.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      inheritList, inheritCount * sizeof(HANDLE), nullptr, nullptr)) {
            hasAttrList = true;
        } else {
            siEx.lpAttributeList = nullptr;
        }
    }

    std::string mode = wanted_.get("mode").asStr();
    std::wstring selfExe = GetSelfExePath();
    std::wstring cmd = L"\"" + selfExe + L"\" --vr-host " + Utf8ToWide(mode);
    PROCESS_INFORMATION pi{};
    DWORD createFlags = CREATE_NO_WINDOW | (hasAttrList ? EXTENDED_STARTUPINFO_PRESENT : 0);
    if (!hasAttrList) siEx.StartupInfo.cb = sizeof(STARTUPINFOW);
    BOOL ok = CreateProcessW(selfExe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             createFlags, nullptr, (appRoot_ + L"\\runtime").c_str(), &siEx.StartupInfo, &pi);
    if (hasAttrList) DeleteProcThreadAttributeList(siEx.lpAttributeList);
    CloseHandle(stdinR);
    CloseHandle(stdoutW);
    if (nulErr != INVALID_HANDLE_VALUE) CloseHandle(nulErr);
    if (!ok) {
        CloseHandle(stdinW);
        CloseHandle(stdoutR);
        closing_ = false;
        phase_ = "host-failed";
        retryAtMs_ = GetTickCount64() + 1800;
        if (frameEv_) SetEvent(frameEv_);
        return;
    }
    if (jobObject_) AssignProcessToJobObject(jobObject_, pi.hProcess);
    CloseHandle(pi.hThread);
    hProcess_ = pi.hProcess;
    hStdinWrite_ = stdinW;
    activeMode_ = mode;
    closing_ = false;
    consumerActive_ = false;
    retryAtMs_ = 0;
    phase_ = "starting";
    uint64_t gen = ++childGen_;
    stdoutThread_ = StartWinThread([this, stdoutR, gen] { stdoutReaderLoop(stdoutR, gen); });
}

void VrManager::configure(const Json& value) {
    ChangedCb cb;
    {
        WinGuard lk(mu_);
        if (disposed_) return;
        Json next = NormalizeVr(value);
        if (next == wanted_) return;
        bool switched = wanted_.get("mode").asStr() != next.get("mode").asStr();
        if (switched || (wanted_.get("tracking").asStr() != "fixed" && next.get("tracking").asStr() == "fixed")) {
            anchorRequest_ = (anchorRequest_ + 1) ? (anchorRequest_ + 1) : 1;
        }
        wanted_ = std::move(next);
        ++key_;
        hasLastHeader_ = false;
        pendingSend_ = false;
        pendingEpoch_ = 0;
        pendingPixels_.clear();

        std::string wantedMode = wanted_.get("mode").asStr();
        bool hasChild = (hProcess_ || hStdinWrite_ || stdoutThread_);
        if (wantedMode == "off") {
            retryAtMs_ = 0;
            phase_ = "off";
            consumerActive_ = false;
            if (hasChild) {
                closing_ = true;
                reconcileNeeded_ = true;
                if (frameEv_) SetEvent(frameEv_);
            } else {
                closing_ = false;
                reconcileNeeded_ = false;
                activeMode_.clear();
            }
        } else if (!isInstalled()) {
            retryAtMs_ = 0;
            phase_ = "missing";
            consumerActive_ = false;
            if (hasChild) {
                closing_ = true;
                reconcileNeeded_ = true;
                if (frameEv_) SetEvent(frameEv_);
            } else {
                closing_ = false;
                reconcileNeeded_ = false;
                activeMode_.clear();
            }
        } else if (switched || !hasChild || activeMode_ != wantedMode) {
            retryAtMs_ = 0;
            if (hasChild && activeMode_ != wantedMode) {
                closing_ = true;
            }
            phase_ = "starting";
            reconcileNeeded_ = true;
            if (frameEv_) SetEvent(frameEv_);
        }
        cb = onChanged_;
    }
    if (cb) cb();
}

bool VrManager::reanchor() {
    ChangedCb cb;
    {
        WinGuard lk(mu_);
        if (disposed_ || wanted_.get("mode").asStr() == "off" || wanted_.get("tracking").asStr() != "fixed") return false;
        anchorRequest_ = (anchorRequest_ + 1) ? (anchorRequest_ + 1) : 1;
        ++key_;
        hasLastHeader_ = false;
        pendingSend_ = false;
        pendingEpoch_ = 0;
        cb = onChanged_;
    }
    if (cb) cb();
    return true;
}

bool VrManager::registerOpenXr(bool enabled, std::string& err) {
    constexpr wchar_t kKey[] = L"Software\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";
    {
        WinGuard lk(mu_);
        syncStableOpenXrLocked();
    }
    if (enabled && !isInstalled()) { err = "缺少 VR 运行组件。"; return false; }
    HKEY hKey = nullptr;
    LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hKey, nullptr);
    if (rc != ERROR_SUCCESS) { err = "无法写入 OpenXR 注册表项。"; return false; }
    if (enabled) {
        DWORD zero = 0;
        rc = RegSetValueExW(hKey, manifestPath_.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&zero), sizeof(zero));
    } else {
        rc = RegDeleteValueW(hKey, manifestPath_.c_str());
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    cleanupStaleOpenXrRegistry();
    if (rc != ERROR_SUCCESS) { err = "更新 OpenXR 注册表失败。"; return false; }
    return true;
}

bool VrManager::submitFrame(int epoch, const uint8_t* pixels, size_t len) {
    constexpr size_t kVrBytes = 640u * 640u * 4u;
    WinGuard lk(mu_);
    if (disposed_ || epoch != key_ || !hStdinWrite_ || closing_ || !consumerActive_ || activeMode_ != wanted_.get("mode").asStr()) return false;
    if (pixels != nullptr && len != kVrBytes) return false;

    uint8_t header[56]{};
    auto putU32 = [&](size_t off, uint32_t v) { std::memcpy(header + off, &v, 4); };
    auto putF32 = [&](size_t off, float v) { std::memcpy(header + off, &v, 4); };

    putU32(0, 0x32524f53u);  // SOR2
    putU32(4, activeMode_ == "openxr" ? 1u : 2u);
    putU32(8, pixels ? static_cast<uint32_t>(kVrBytes) : 0u);
    putF32(12, static_cast<float>(wanted_.get("width").asNum(0.55)));
    putF32(16, static_cast<float>(wanted_.get("x").asNum(0.0)));
    putF32(20, static_cast<float>(wanted_.get("y").asNum(-0.35)));
    putF32(24, static_cast<float>(wanted_.get("distance").asNum(1.15)));
    putU32(28, 0u);  // lease = 0

    // Hamilton quaternion qY * qX * qZ
    constexpr double kPi = 3.14159265358979323846;
    double ry = std::fmod(wanted_.get("yaw").asNum(0.0), 360.0) * kPi / 360.0;
    double rx = std::fmod(wanted_.get("pitch").asNum(0.0), 360.0) * kPi / 360.0;
    double rz = std::fmod(wanted_.get("roll").asNum(0.0), 360.0) * kPi / 360.0;
    double sy = std::sin(ry), cy = std::cos(ry);
    double sx = std::sin(rx), cx = std::cos(rx);
    double sz = std::sin(rz), cz = std::cos(rz);
    putF32(32, static_cast<float>(cy * sx * cz + sy * cx * sz));
    putF32(36, static_cast<float>(sy * cx * cz - cy * sx * sz));
    putF32(40, static_cast<float>(cy * cx * sz - sy * sx * cz));
    putF32(44, static_cast<float>(cy * cx * cz + sy * sx * sz));
    putU32(48, wanted_.get("tracking").asStr() == "fixed" ? 1u : 0u);
    putU32(52, anchorRequest_);

    // Enqueue into single-slot latest-frame buffer (never blocks on WriteFile under lock!)
    std::memcpy(pendingHeader_, header, 56);
    pendingGen_ = childGen_;
    pendingEpoch_ = epoch;
    pendingHasPixels_ = (pixels != nullptr);
    if (pixels) {
        pendingPixels_.assign(pixels, pixels + kVrBytes);
    } else {
        pendingPixels_.clear();
    }
    pendingSend_ = true;
    if (frameEv_) SetEvent(frameEv_);
    return true;
}

void VrManager::pause() {
    WinGuard lk(mu_);
    hasLastHeader_ = false;
    pendingSend_ = false;
    pendingEpoch_ = 0;
    ++key_;
}

int VrManager::demandEpoch() const {
    WinGuard lk(mu_);
    return (hProcess_ && !closing_ && !reconcileNeeded_ && consumerActive_ && activeMode_ == wanted_.get("mode").asStr()) ? key_ : -1;
}

bool VrManager::isConsumerActive() const {
    WinGuard lk(mu_);
    return consumerActive_;
}

Json VrManager::stateJson() const {
    WinGuard lk(mu_);
    Json out = wanted_;
    out["phase"] = phase_;
    out["installed"] = isInstalled();
    return out;
}

void VrManager::writerLoop() {
    HANDLE waits[2] = {stopWriterEv_, frameEv_};
    std::vector<uint8_t> localPixels;
    while (true) {
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, 650);
        if (w == WAIT_OBJECT_0) break;

        HANDLE dupPipe = nullptr;
        uint8_t hdr[56]{};
        bool doFrame = false;
        bool doLease = false;
        bool hasPix = false;
        uint64_t gen = 0;
        int frameEpoch = 0;
        bool needChildTransition = false;
        HANDLE cleanupProc = nullptr, cleanupOutTh = nullptr, cleanupIn = nullptr;
        ChangedCb notifyCb;
        {
            WinGuard lk(mu_);
            if (disposed_) break;
            std::string wantedMode = wanted_.get("mode").asStr();
            bool hasChild = (hProcess_ || hStdinWrite_ || stdoutThread_);
            bool retryDue = (retryAtMs_ > 0 && GetTickCount64() >= retryAtMs_ && wantedMode != "off");
            bool modeMismatch = (reconcileNeeded_ && hasChild && (wantedMode == "off" || !isInstalled() || activeMode_ != wantedMode));
            bool needStartOnly = (reconcileNeeded_ && !hasChild);

            if (retryDue || modeMismatch) {
                // Strictly stop old --vr-host FIRST; launchLocked() happens ONLY AFTER joinAndCloseChild() completes!
                stopChildLocked(wantedMode != "off", cleanupProc, cleanupOutTh, cleanupIn);
                needChildTransition = true;
            } else if (needStartOnly) {
                reconcileNeeded_ = false;
                retryAtMs_ = 0;
                if (wantedMode == "off") {
                    closing_ = false;
                    phase_ = "off";
                } else {
                    launchLocked();
                }
                notifyCb = onChanged_;
            } else if (pendingSend_ && hStdinWrite_ && !closing_ && !reconcileNeeded_ && consumerActive_ &&
                       pendingGen_ == childGen_ && pendingEpoch_ == key_) {
                if (DuplicateHandle(GetCurrentProcess(), hStdinWrite_, GetCurrentProcess(), &dupPipe, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                    std::memcpy(hdr, pendingHeader_, 56);
                    hasPix = pendingHasPixels_;
                    if (hasPix) localPixels.swap(pendingPixels_);
                    gen = childGen_;
                    frameEpoch = pendingEpoch_;
                    pendingSend_ = false;
                    doFrame = true;
                }
            } else if (w == WAIT_TIMEOUT && hasLastHeader_ && hStdinWrite_ && !closing_ && !reconcileNeeded_ &&
                       consumerActive_ && activeMode_ == wantedMode) {
                if (DuplicateHandle(GetCurrentProcess(), hStdinWrite_, GetCurrentProcess(), &dupPipe, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                    std::memcpy(hdr, lastHeader_, 56);
                    gen = childGen_;
                    doLease = true;
                }
            }
        }

        if (needChildTransition) {
            // Wait until the previous --vr-host process has fully exited and released VR shared memory
            joinAndCloseChild(cleanupProc, cleanupOutTh, cleanupIn);
            {
                WinGuard lk(mu_);
                if (disposed_) break;
                reconcileNeeded_ = false;
                retryAtMs_ = 0;
                std::string wantedMode = wanted_.get("mode").asStr();
                if (wantedMode == "off") {
                    closing_ = false;
                    phase_ = "off";
                } else if (!isInstalled()) {
                    closing_ = false;
                    phase_ = "missing";
                } else if (!hProcess_) {
                    launchLocked();
                }
                notifyCb = onChanged_;
            }
            if (notifyCb) notifyCb();
            continue;
        }
        if (notifyCb) {
            notifyCb();
            continue;
        }

        if (!dupPipe) continue;
        bool writeOk = true;
        DWORD written = 0;
        if (!WriteFile(dupPipe, hdr, 56, &written, nullptr) || written != 56) {
            writeOk = false;
        } else if (doFrame && hasPix) {
            size_t off = 0;
            while (off < localPixels.size()) {
                DWORD chunk = static_cast<DWORD>(std::min<size_t>(localPixels.size() - off, 65536));
                if (!WriteFile(dupPipe, localPixels.data() + off, chunk, &written, nullptr) || written != chunk) {
                    writeOk = false;
                    break;
                }
                off += written;
            }
        }
        CloseHandle(dupPipe);

        if (doFrame) {
            WinGuard lk(mu_);
            if (childGen_ == gen && writeOk) {
                // Only cache lastHeader_ if epoch has not changed (e.g. pause() or configure() did not invalidate it) and not closing
                if (hasPix && frameEpoch == key_ && !closing_ && !disposed_ && !reconcileNeeded_ && consumerActive_ &&
                    activeMode_ == wanted_.get("mode").asStr()) {
                    std::memcpy(lastHeader_, hdr, 56);
                    uint32_t zero = 0, one = 1;
                    std::memcpy(lastHeader_ + 8, &zero, 4);
                    std::memcpy(lastHeader_ + 28, &one, 4);
                    hasLastHeader_ = true;
                } else {
                    hasLastHeader_ = false;
                }
            } else if (childGen_ == gen && !writeOk && !disposed_ && !closing_) {
                hasLastHeader_ = false;
                retryAtMs_ = GetTickCount64() + 1800;
            }
        } else if (doLease && !writeOk) {
            WinGuard lk(mu_);
            if (childGen_ == gen && !disposed_ && !closing_) {
                hasLastHeader_ = false;
                retryAtMs_ = GetTickCount64() + 1800;
            }
        }
    }
}

// ============================================================================
// 5. Fh6Manager
// ============================================================================

Json Fh6Manager::ConfiguredRelay(const Json& desktopSettings) {
    const auto& v = desktopSettings.get("fh6Relay");
    auto portOf = [&](const char* k, int def) {
        const auto& n = v.get(k);
        return (n.isNumber() && std::floor(n.n) == n.n && n.n >= 1 && n.n <= 65535) ? static_cast<int>(n.n) : def;
    };
    Json out = Json::object();
    out["enabled"] = v.get("enabled").asBool(false);
    out["listenPort"] = portOf("listenPort", 20067);
    out["forwardPort"] = portOf("forwardPort", 20066);
    return out;
}

Json Fh6Manager::NormalizeCapture(const Json& value) {
    Json out = Json::object();
    out["enabled"] = value.get("enabled").asBool(false);
    const auto& p = value.get("port");
    int port = (p.isNumber() && std::floor(p.n) == p.n && p.n >= 1 && p.n <= 65535) ? static_cast<int>(p.n) : 20066;
    out["port"] = port;
    return out;
}

void Fh6Manager::init(const std::wstring& appRoot, const std::wstring& dataRoot, int bridgePort,
                      SaveSettingsFn saveFn, PublishCaptureFn onCapture, PublishHandoffFn onHandoff) {
    WinGuard lk(mu_);
    disposed_ = false;
    appRoot_ = appRoot;
    dataRoot_ = dataRoot;
    bridgePort_ = bridgePort;
    saveFn_ = std::move(saveFn);
    onCapture_ = std::move(onCapture);
    onHandoff_ = std::move(onHandoff);
    captureCfg_ = NormalizeCapture(Json::object());
    if (!stopCaptureEv_) stopCaptureEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopHandoffEv_) stopHandoffEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

void Fh6Manager::joinOrRetireThread(HANDLE hThread) {
    if (!hThread) return;
    if (GetThreadId(hThread) == GetCurrentThreadId()) {
        WinGuard lk(mu_);
        retiringThreads_.push_back(hThread);
        return;
    }
    WaitForSingleObject(hThread, 2500);
    CloseHandle(hThread);
}

void Fh6Manager::reapRetiringThreads(bool waitAll) {
    std::vector<HANDLE> toCheck;
    {
        WinGuard lk(mu_);
        if (retiringThreads_.empty()) return;
        toCheck.swap(retiringThreads_);
    }
    std::vector<HANDLE> keep;
    DWORD curTid = GetCurrentThreadId();
    for (HANDLE h : toCheck) {
        if (!h) continue;
        if (GetThreadId(h) == curTid) {
            keep.push_back(h);
            continue;
        }
        DWORD w = WaitForSingleObject(h, waitAll ? 2500 : 0);
        if (w == WAIT_OBJECT_0 || waitAll) {
            CloseHandle(h);
        } else {
            keep.push_back(h);
        }
    }
    if (!keep.empty()) {
        WinGuard lk(mu_);
        retiringThreads_.insert(retiringThreads_.end(), keep.begin(), keep.end());
    }
}

void Fh6Manager::stopHandoffThreadLocked(HANDLE& outOldThread) {
    if (stopHandoffEv_) SetEvent(stopHandoffEv_);
    outOldThread = handoffThread_;
    handoffThread_ = nullptr;
}

void Fh6Manager::dispose() {
    int pendingHid = 0;
    {
        WinGuard lk(mu_);
        onCapture_ = nullptr;
        onHandoff_ = nullptr;
        if (handoffActive_) pendingHid = handoffId_;
    }
    if (pendingHid > 0) {
        finishHandoff(pendingHid, "应用正在退出，已取消切换。", true);
    }

    HANDLE capTh = nullptr;
    HANDLE hoTh = nullptr;
    {
        WinGuard lk(mu_);
        disposed_ = true;
        handoffActive_ = false;
        ++handoffId_;
        stopHandoffThreadLocked(hoTh);
        stopCaptureLocked(capTh);
    }
    joinOrRetireThread(hoTh);
    joinOrRetireThread(capTh);
    reapRetiringThreads(true);
    if (stopHandoffEv_) { CloseHandle(stopHandoffEv_); stopHandoffEv_ = nullptr; }
    if (stopCaptureEv_) { CloseHandle(stopCaptureEv_); stopCaptureEv_ = nullptr; }
}

// Signals active capture thread to abort and close its pipe; caller MUST join/close outOldThread outside mu_
void Fh6Manager::stopCaptureLocked(HANDLE& outOldThread) {
    ++captureSessionGen_;
    if (stopCaptureEv_) SetEvent(stopCaptureEv_);
    if (hPipe_ != INVALID_HANDLE_VALUE) {
        CancelIoEx(hPipe_, nullptr);
    }
    outOldThread = captureThread_;
    captureThread_ = nullptr;
}

bool Fh6Manager::cancelActiveHandoffOpLocked() {
    int activeHid = 0;
    {
        WinGuard lk(mu_);
        if (handoffActive_) activeHid = handoffId_;
    }
    if (activeHid <= 0) return true;
    return finishHandoffOpLocked(activeHid, "切换已取消。", true);
}

void Fh6Manager::restoreFromSettings(const Json& desktopSettings) {
    Json effective = desktopSettings.isObject() ? desktopSettings : Json::object();
    const auto& pending = effective.get("fh6PendingMode");
    if (pending.isObject()) {
        std::string mode = pending.get("mode").asStr();
        const auto& previous = pending.get("previous");
        std::string targetKey = (mode == "relay") ? "fh6Relay" : (mode == "capture") ? "fh6Capture" : "";
        std::string otherKey = (mode == "relay") ? "fh6Capture" : "fh6Relay";
        // A pending marker while the previous route is still enabled means the handoff did not complete; roll back.
        if (!targetKey.empty() && effective.get(otherKey).get("enabled").asBool(false) && previous.isObject()) {
            Json cleanPrev = (mode == "relay") ? ConfiguredRelay(Json::object({{"fh6Relay", previous}})) : NormalizeCapture(previous);
            effective[targetKey] = cleanPrev;
            if (saveFn_) saveFn_(targetKey, cleanPrev);
        }
        if (saveFn_) saveFn_("fh6PendingMode", Json(nullptr));
    }

    PublishCaptureFn cb;
    Json st;
    {
        WinGuard lk(mu_);
        cachedRelay_ = ConfiguredRelay(effective);
        captureCfg_ = NormalizeCapture(effective.get("fh6Capture"));
        capturePhase_ = captureCfg_.get("enabled").asBool(false) ? "permission-required" : "disabled";
        captureError_.clear();
        cb = onCapture_;
        st = getCaptureStateLocked();
    }
    if (cb) cb(st);
}

Json Fh6Manager::getCaptureStateLocked() const {
    Json out = captureCfg_;
    out["phase"] = capturePhase_;
    if (!captureError_.empty()) out["error"] = captureError_;
    return out;
}

Json Fh6Manager::getCaptureState() const {
    WinGuard lk(mu_);
    return getCaptureStateLocked();
}

Json Fh6Manager::getRelayState(const Json& desktopSettings) {
    Json cur = ConfiguredRelay(desktopSettings);
    {
        WinGuard lk(mu_);
        cachedRelay_ = cur;
    }
    std::string body;
    if (HttpGetLocal(bridgePort_, L"/telemetry-status", body, 1200)) {
        Json parsed;
        if (JsonParser::parse(body, parsed) && parsed.get("horizonRelay").isObject()) {
            Json val = parsed.get("horizonRelay");
            if (val.get("enabled").asBool(false) == cur.get("enabled").asBool(false) &&
                val.get("listenPort").asInt(0) == cur.get("listenPort").asInt(0) &&
                val.get("forwardPort").asInt(0) == cur.get("forwardPort").asInt(0)) {
                WinGuard lk(mu_);
                if (handoffActive_) {
                    Json h = Json::object(); h["mode"] = handoffMode_; h["id"] = handoffId_;
                    val["handoff"] = std::move(h);
                } else {
                    val["handoff"] = nullptr;
                }
                return val;
            }
        }
    }
    cur["phase"] = cur.get("enabled").asBool(false) ? "starting" : "disabled";
    WinGuard lk(mu_);
    if (handoffActive_) {
        Json h = Json::object(); h["mode"] = handoffMode_; h["id"] = handoffId_;
        cur["handoff"] = std::move(h);
    } else {
        cur["handoff"] = nullptr;
    }
    return cur;
}

Json Fh6Manager::readCurrentDesktopSettings(const Json& fallback) const {
    std::wstring fp = dataRoot_ + L"\\runtime\\desktop.json";
    std::string text;
    Json parsed;
    if (ReadFileText(fp, text, 256 * 1024) && JsonParser::parse(text, parsed) && parsed.isObject()) {
        return parsed;
    }
    return fallback;
}

Json Fh6Manager::configureRelay(const Json& desktopSettings, const Json& input) {
    WinGuard opLk(opMu_);
    if (disposed_) {
        Json r = Json::object(); r["ok"] = false; r["state"] = ConfiguredRelay(desktopSettings); r["error"] = "服务已退出。"; return r;
    }
    reapRetiringThreads(false);
    Json beforeCancelSettings = readCurrentDesktopSettings(desktopSettings);
    bool wasRelayEnabledBeforeCancel = ConfiguredRelay(beforeCancelSettings).get("enabled").asBool(false);
    if (!cancelActiveHandoffOpLocked()) {
        Json prevSt = ConfiguredRelay(readCurrentDesktopSettings(beforeCancelSettings));
        prevSt["phase"] = prevSt.get("enabled").asBool(false) ? "starting" : "disabled";
        Json r = Json::object(); r["ok"] = false; r["state"] = std::move(prevSt); r["error"] = "未能取消上一次切换。"; return r;
    }

    Json latestSettings = readCurrentDesktopSettings(beforeCancelSettings);
    Json prev = ConfiguredRelay(latestSettings);
    {
        WinGuard lk(mu_);
        cachedRelay_ = prev;
    }
    auto invalid = [&](const std::string& msg) {
        Json st = prev;
        st["phase"] = prev.get("enabled").asBool(false) ? "starting" : "disabled";
        Json r = Json::object(); r["ok"] = false; r["state"] = std::move(st); r["error"] = msg; return r;
    };

    if (input.get("enabled").isBool() && !input.get("enabled").b &&
        (prev.get("enabled").asBool(false) || wasRelayEnabledBeforeCancel || !input.has("listenPort") || !input.has("forwardPort"))) {
        Json next = prev; next["enabled"] = false;
        if (!saveFn_ || !saveFn_("fh6Relay", next)) return invalid("无法保存地平线 6 转发设置。");
        { WinGuard lk(mu_); cachedRelay_ = next; }
        next["phase"] = "disabled";
        Json r = Json::object(); r["ok"] = true; r["state"] = std::move(next); return r;
    }

    if (!input.get("enabled").isBool() || !input.get("listenPort").isNumber() || !input.get("forwardPort").isNumber()) {
        return invalid("端口须为 1–65535 的整数。");
    }
    double lp = input.get("listenPort").n, fp = input.get("forwardPort").n;
    if (std::floor(lp) != lp || std::floor(fp) != fp || lp < 1 || lp > 65535 || fp < 1 || fp > 65535) {
        return invalid("端口须为 1–65535 的整数。");
    }
    int listenPort = static_cast<int>(lp), forwardPort = static_cast<int>(fp);
    if (listenPort == forwardPort) return invalid("接收端口与转发端口不能相同。");
    if (listenPort >= 5200 && listenPort <= 5300) return invalid("接收端口不能使用游戏的发送端口范围 5200–5300。");

    int fallbackPort = 0;
    std::string stText;
    if (ReadFileText(dataRoot_ + L"\\settings.json", stText, 256 * 1024)) {
        Json sj;
        if (JsonParser::parse(stText, sj)) fallbackPort = sj.get("horizonForwardPort").asInt(0);
    }
    if (listenPort == 20778 || forwardPort == 20778 ||
        (fallbackPort > 0 && (listenPort == fallbackPort || forwardPort == fallbackPort))) {
        return invalid("请选择一个未被 SRO 其它遥测入口使用的端口。");
    }

    bool replaceOther = input.get("enabled").b && input.get("replaceOther").asBool(false);
    bool shouldHandoff = false;
    {
        WinGuard lk(mu_);
        shouldHandoff = replaceOther && captureCfg_.get("enabled").asBool(false);
    }

    if (shouldHandoff) {
        Json pending = Json::object();
        pending["mode"] = "relay";
        pending["previous"] = prev;
        if (!saveFn_ || !saveFn_("fh6PendingMode", pending)) {
            return invalid("未能保存采集切换。");
        }
    }

    int hid = 0;
    HANDLE oldHoTh = nullptr;
    {
        WinGuard lk(mu_);
        if (shouldHandoff) {
            stopHandoffThreadLocked(oldHoTh);
            handoffActive_ = true;
            hid = ++handoffId_;
            handoffMode_ = "relay";
            handoffOther_ = "capture";
            handoffPrevious_ = prev;
        }
    }
    joinOrRetireThread(oldHoTh);

    Json next = Json::object();
    next["enabled"] = input.get("enabled").b;
    next["listenPort"] = listenPort;
    next["forwardPort"] = forwardPort;
    if (!saveFn_ || !saveFn_("fh6Relay", next)) {
        if (hid > 0) {
            finishHandoffOpLocked(hid, "无法保存地平线 6 转发设置。");
        }
        return invalid("无法保存地平线 6 转发设置。");
    }
    { WinGuard lk(mu_); cachedRelay_ = next; }

    Json st = next;
    st["phase"] = next.get("enabled").b ? "starting" : "disabled";
    Json r = Json::object();
    r["ok"] = true;
    r["state"] = std::move(st);
    if (hid > 0) {
        Json h = Json::object(); h["mode"] = "relay"; h["id"] = hid;
        r["handoff"] = std::move(h);
        WinGuard lk(mu_);
        if (!disposed_ && handoffActive_ && handoffId_ == hid) {
            if (stopHandoffEv_) ResetEvent(stopHandoffEv_);
            handoffThread_ = StartWinThread([this, hid, listenPort, forwardPort] {
                watchRelayHandoff(hid, listenPort, forwardPort);
            });
        }
    }
    return r;
}

void Fh6Manager::watchRelayHandoff(int hid, int listenPort, int forwardPort) {
    double deadline = NowMonotonicMs() + 5000.0;
    std::string lastErr;
    while (NowMonotonicMs() < deadline && !disposed_) {
        {
            WinGuard lk(mu_);
            if (!handoffActive_ || handoffId_ != hid) return;
        }
        std::string body;
        if (HttpGetLocal(bridgePort_, L"/telemetry-status", body, 800)) {
            Json parsed;
            if (JsonParser::parse(body, parsed) && parsed.get("horizonRelay").isObject()) {
                const auto& rel = parsed.get("horizonRelay");
                if (rel.get("enabled").asBool(false) &&
                    rel.get("listenPort").asInt(0) == listenPort &&
                    rel.get("forwardPort").asInt(0) == forwardPort) {
                    std::string ph = rel.get("phase").asStr();
                    if (ph == "listening" || ph == "relaying") {
                        finishHandoff(hid, "");
                        return;
                    }
                    if (ph == "error") lastErr = rel.get("error").asStr("直收与转发未就绪。");
                }
            }
        }
        if (stopHandoffEv_) {
            if (WaitForSingleObject(stopHandoffEv_, 150) == WAIT_OBJECT_0) return;
        } else {
            Sleep(150);
        }
    }
    if (disposed_) return;
    finishHandoff(hid, lastErr.empty() ? "未能确认直收端口已就绪。" : lastErr);
}

void Fh6Manager::watchCaptureHandoff(int hid) {
    // Do NOT enforce an arbitrary 30s wall-clock timeout while waiting for user UAC confirmation.
    // Handoff finishes cleanly when startCaptureAuthorize reports waiting/capturing/denied/error,
    // or is canceled immediately via stopHandoffEv_ if the user cancels or switches mode.
    (void)hid;
    if (stopHandoffEv_) {
        WaitForSingleObject(stopHandoffEv_, INFINITE);
    }
}

bool Fh6Manager::finishHandoff(int hid, const std::string& error, bool quiet) {
    // Fast pre-check outside opMu_ so retiring capture/handoff threads exit immediately
    // if configureRelay/configureCapture already canceled this handoff under opMu_.
    {
        WinGuard lk(mu_);
        if (disposed_ || !handoffActive_ || handoffId_ != hid) return true;
    }
    WinGuard opLk(opMu_);
    return finishHandoffOpLocked(hid, error, quiet);
}

bool Fh6Manager::finishHandoffOpLocked(int hid, const std::string& error, bool quiet) {
    std::string mode, other;
    Json prev, otherDisableVal;
    std::string otherSaveKey;
    HANDLE oldHoTh = nullptr;
    PublishCaptureFn capCb;
    Json capSt;
    bool notifyCap = false;
    {
        WinGuard lk(mu_);
        if (disposed_ || !handoffActive_ || handoffId_ != hid) return true;
        handoffActive_ = false;
        ++handoffId_;
        mode = handoffMode_;
        other = handoffOther_;
        prev = handoffPrevious_;
        stopHandoffThreadLocked(oldHoTh);
        if (error.empty()) {
            if (other == "capture") {
                otherSaveKey = "fh6Capture";
                otherDisableVal = captureCfg_;
                otherDisableVal["enabled"] = false;
            } else if (other == "relay") {
                otherSaveKey = "fh6Relay";
                otherDisableVal = cachedRelay_;
                otherDisableVal["enabled"] = false;
            }
        }
    }
    joinOrRetireThread(oldHoTh);

    std::string finalErr = error;
    if (finalErr.empty() && !otherSaveKey.empty()) {
        if (!saveFn_ || !saveFn_(otherSaveKey, otherDisableVal)) {
            finalErr = "未能关闭原采集方式。";
        } else {
            HANDLE oldCapTh = nullptr;
            {
                WinGuard lk(mu_);
                if (other == "capture") {
                    stopCaptureLocked(oldCapTh);
                    captureCfg_ = otherDisableVal;
                    capturePhase_ = "disabled";
                    captureError_.clear();
                    capCb = onCapture_;
                    capSt = getCaptureStateLocked();
                    notifyCap = true;
                } else if (other == "relay") {
                    cachedRelay_ = otherDisableVal;
                }
            }
            joinOrRetireThread(oldCapTh);
        }
    }

    if (!finalErr.empty()) {
        HANDLE rollbackCapTh = nullptr;
        std::string rollbackKey;
        {
            WinGuard lk(mu_);
            if (mode == "relay") {
                cachedRelay_ = prev;
                rollbackKey = "fh6Relay";
            } else if (mode == "capture") {
                stopCaptureLocked(rollbackCapTh);
                captureCfg_ = prev;
                capturePhase_ = prev.get("enabled").asBool(false) ? "permission-required" : "disabled";
                captureError_.clear();
                rollbackKey = "fh6Capture";
                capCb = onCapture_;
                capSt = getCaptureStateLocked();
                notifyCap = true;
            }
        }
        joinOrRetireThread(rollbackCapTh);
        if (!rollbackKey.empty() && (!saveFn_ || !saveFn_(rollbackKey, prev))) {
            PublishHandoffFn cb;
            Json result = Json::object();
            {
                WinGuard lk(mu_);
                result["mode"] = mode;
                result["id"] = hid;
                result["error"] = finalErr + " 未能恢复设置。";
                result["relay"] = cachedRelay_;
                result["capture"] = getCaptureStateLocked();
                cb = onHandoff_;
            }
            if (notifyCap && capCb) capCb(capSt);
            if (cb) cb(result);
            return false;  // Keep fh6PendingMode so startup can retry the rollback
        }
    }

    if (saveFn_ && !saveFn_("fh6PendingMode", Json(nullptr))) {
        PublishHandoffFn cb;
        Json result = Json::object();
        {
            WinGuard lk(mu_);
            result["mode"] = mode;
            result["id"] = hid;
            result["error"] = finalErr.empty() ? "未能清除切换记录。" : finalErr;
            result["relay"] = cachedRelay_;
            result["capture"] = getCaptureStateLocked();
            cb = onHandoff_;
        }
        if (notifyCap && capCb) capCb(capSt);
        if (cb) cb(result);
        return false;
    }

    PublishHandoffFn cb;
    Json result = Json::object();
    {
        WinGuard lk(mu_);
        result["mode"] = mode;
        result["id"] = hid;
        result["error"] = quiet ? "" : finalErr;
        result["relay"] = cachedRelay_;
        result["capture"] = getCaptureStateLocked();
        cb = onHandoff_;
    }
    if (notifyCap && capCb) capCb(capSt);
    if (cb) cb(result);
    return true;
}

void Fh6Manager::startCaptureAuthorize() {
    uint64_t gen = 0;
    int port = 20066;
    HANDLE oldTh = nullptr;
    PublishCaptureFn initCb;
    Json initSt;
    {
        WinGuard lk(mu_);
        stopCaptureLocked(oldTh);
        gen = captureSessionGen_;
        port = captureCfg_.get("port").asInt(20066);
        capturePhase_ = "authorizing";
        captureError_.clear();
        initCb = onCapture_;
        initSt = getCaptureStateLocked();
    }
    joinOrRetireThread(oldTh);
    if (initCb) initCb(initSt);

    {
        WinGuard lk(mu_);
        if (disposed_ || captureSessionGen_ != gen) return;
        if (stopCaptureEv_) ResetEvent(stopCaptureEv_);
        captureThread_ = StartWinThread([this, gen, port]() {
            std::string nonce = RandomHex(16);
            DWORD pid = GetCurrentProcessId();
            std::wstring pipeName = L"\\\\.\\pipe\\SimRacingOverlay-FH6-Control-" + std::to_wstring(pid) + L"-" + Utf8ToWide(nonce);
            HANDLE pipe = CreateNamedPipeW(
                pipeName.c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                1, 4096, 4096, 0, nullptr);

            auto releasePipe = [&]() {
                if (pipe != INVALID_HANDLE_VALUE) {
                    {
                        WinGuard lk(mu_);
                        if (hPipe_ == pipe) hPipe_ = INVALID_HANDLE_VALUE;
                    }
                    DisconnectNamedPipe(pipe);
                    CloseHandle(pipe);
                    pipe = INVALID_HANDLE_VALUE;
                }
            };
            auto fail = [&](const std::string& ph, const std::string& msg) {
                releasePipe();
                PublishCaptureFn cb;
                Json st;
                int hid = 0;
                {
                    WinGuard lk(mu_);
                    if (captureSessionGen_ != gen) return;
                    capturePhase_ = ph;
                    captureError_ = msg;
                    st = getCaptureStateLocked();
                    cb = onCapture_;
                    if (handoffActive_ && handoffMode_ == "capture") hid = handoffId_;
                }
                if (cb) cb(st);
                if (hid > 0) finishHandoff(hid, msg);
            };

            if (pipe == INVALID_HANDLE_VALUE) { fail("error", "无法建立 FH6 采集控制通道。"); return; }
            {
                WinGuard lk(mu_);
                if (disposed_ || captureSessionGen_ != gen) { CloseHandle(pipe); pipe = INVALID_HANDLE_VALUE; return; }
                hPipe_ = pipe;
            }

            std::wstring helperExe = appRoot_ + L"\\runtime\\SimRacingHorizonLocalCopy.exe";
            std::wstring cmd = L"\"" + helperExe + L"\" elevate " + std::to_wstring(pid) + L" " + Utf8ToWide(nonce);
            STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(helperExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                fail("error", "无法启动 FH6 采集。");
                return;
            }
            CloseHandle(pi.hThread);
            // Wait patiently (INFINITE) for the user to confirm or cancel UAC; cancel immediately if user cancels/switches/exits.
            HANDLE procWaits[2] = {stopCaptureEv_, pi.hProcess};
            DWORD pw = WaitForMultipleObjects(2, procWaits, FALSE, INFINITE);
            if (pw == WAIT_OBJECT_0 || disposed_) {
                TerminateProcess(pi.hProcess, 0);
                CloseHandle(pi.hProcess);
                releasePipe();
                return;
            }
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(pi.hProcess);
            if (exitCode == 1223) { fail("denied", "已取消 Windows 管理员授权。"); return; }
            if (exitCode != 0) { fail("error", "Windows 无法启动 FH6 管理员采集（错误码 " + std::to_string(exitCode) + "）。"); return; }

            // Overlapped ConnectNamedPipe with generous 30s timeout (covers AV cold-scan of elevated .NET helper)
            OVERLAPPED ovConn{};
            ovConn.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            bool connected = false;
            bool connAborted = false;
            if (ConnectNamedPipe(pipe, &ovConn)) {
                connected = true;
            } else {
                DWORD gle = GetLastError();
                if (gle == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (gle == ERROR_IO_PENDING) {
                    HANDLE connWaits[2] = {stopCaptureEv_, ovConn.hEvent};
                    DWORD cw = WaitForMultipleObjects(2, connWaits, FALSE, 30000);
                    if (cw == WAIT_OBJECT_0 + 1) {
                        DWORD dummy = 0;
                        connected = GetOverlappedResult(pipe, &ovConn, &dummy, FALSE) != FALSE;
                    } else {
                        connAborted = (cw == WAIT_OBJECT_0);
                        if (CancelIoEx(pipe, &ovConn)) {
                            DWORD dummy = 0;
                            GetOverlappedResult(pipe, &ovConn, &dummy, TRUE);
                        }
                    }
                }
            }
            CloseHandle(ovConn.hEvent);
            if (connAborted || disposed_) {
                releasePipe();
                return;
            }
            if (!connected) {
                fail("error", "FH6 采集未建立连接。");
                return;
            }

            int serial = 0;
            {
                WinGuard lk(mu_);
                serial = ++captureSerial_;
            }
            std::string initMsg = std::to_string(serial) + " " + std::to_string(port) + "\n";
            OVERLAPPED ovW{};
            ovW.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD written = 0;
            bool writeOk = false;
            bool writeAborted = false;
            if (WriteFile(pipe, initMsg.data(), static_cast<DWORD>(initMsg.size()), &written, &ovW)) {
                writeOk = (written == initMsg.size());
            } else if (GetLastError() == ERROR_IO_PENDING) {
                HANDLE wWaits[2] = {stopCaptureEv_, ovW.hEvent};
                DWORD ww = WaitForMultipleObjects(2, wWaits, FALSE, 3000);
                if (ww == WAIT_OBJECT_0 + 1) {
                    writeOk = (GetOverlappedResult(pipe, &ovW, &written, FALSE) != FALSE && written == initMsg.size());
                } else {
                    writeAborted = (ww == WAIT_OBJECT_0);
                    if (CancelIoEx(pipe, &ovW)) {
                        DWORD dummy = 0;
                        GetOverlappedResult(pipe, &ovW, &dummy, TRUE);
                    }
                }
            }
            CloseHandle(ovW.hEvent);
            if (writeAborted || disposed_) {
                releasePipe();
                return;
            }
            if (!writeOk) {
                fail("error", "无法发送 FH6 采集配置。");
                return;
            }

            OVERLAPPED ovR{};
            ovR.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            std::string data;
            char buf[256];
            while (!disposed_) {
                ResetEvent(ovR.hEvent);
                DWORD got = 0;
                BOOL rOk = ReadFile(pipe, buf, sizeof(buf), &got, &ovR);
                if (!rOk) {
                    DWORD gle = GetLastError();
                    if (gle == ERROR_IO_PENDING) {
                        HANDLE rWaits[2] = {stopCaptureEv_, ovR.hEvent};
                        DWORD rw = WaitForMultipleObjects(2, rWaits, FALSE, INFINITE);
                        if (rw != WAIT_OBJECT_0 + 1) {
                            if (CancelIoEx(pipe, &ovR)) {
                                DWORD dummy = 0;
                                GetOverlappedResult(pipe, &ovR, &dummy, TRUE);
                            }
                            break;
                        }
                        if (!GetOverlappedResult(pipe, &ovR, &got, FALSE) || got == 0) break;
                    } else {
                        break;
                    }
                } else if (got == 0) {
                    break;
                }

                data.append(buf, got);
                size_t nl = 0;
                while ((nl = data.find('\n')) != std::string::npos) {
                    std::string line = data.substr(0, nl);
                    data.erase(0, nl + 1);
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (line.rfind("error ", 0) == 0) {
                        std::string detail = line.substr(6);
                        CloseHandle(ovR.hEvent);
                        fail("error", detail.empty() ? "FH6 采集无法读取本机数据。" : ("FH6 采集无法读取本机数据（" + detail + "）。"));
                        return;
                    }
                    char phBuf[32]{};
                    int sNum = 0, pNum = 0;
                    if (sscanf_s(line.c_str(), "%31s %d %d", phBuf, static_cast<unsigned>(sizeof(phBuf)), &sNum, &pNum) == 3) {
                        std::string ph(phBuf);
                        if (ph == "waiting" || ph == "capturing") {
                            PublishCaptureFn cb; Json st; int hid = 0;
                            {
                                WinGuard lk(mu_);
                                if (captureSessionGen_ == gen && sNum == captureSerial_ && pNum == captureCfg_.get("port").asInt(0)) {
                                    capturePhase_ = ph; captureError_.clear();
                                    st = getCaptureStateLocked(); cb = onCapture_;
                                    if (handoffActive_ && handoffMode_ == "capture") hid = handoffId_;
                                }
                            }
                            if (cb) cb(st);
                            if (hid > 0) finishHandoff(hid, "");
                        }
                    }
                }
                if (data.size() > 256) {
                    CloseHandle(ovR.hEvent);
                    fail("error", "FH6 采集返回了无效状态。");
                    return;
                }
            }
            CloseHandle(ovR.hEvent);
            fail("error", "FH6 采集已退出。");
        });
    }
}

Json Fh6Manager::configureCapture(const Json& desktopSettings, const Json& input) {
    WinGuard opLk(opMu_);
    if (disposed_) {
        WinGuard lk(mu_);
        Json r = Json::object(); r["ok"] = false; r["state"] = getCaptureStateLocked(); r["error"] = "服务已退出。"; return r;
    }
    reapRetiringThreads(false);
    if (!cancelActiveHandoffOpLocked()) {
        WinGuard lk(mu_);
        Json r = Json::object(); r["ok"] = false; r["state"] = getCaptureStateLocked(); r["error"] = "未能取消上一次切换。"; return r;
    }

    // Always synchronize cachedRelay_ from latest on-disk desktop.json after any handoff cancel/rollback
    Json actualRelay = ConfiguredRelay(readCurrentDesktopSettings(desktopSettings));
    {
        WinGuard lk(mu_);
        cachedRelay_ = actualRelay;
    }

    if (!input.isObject() || !input.get("enabled").isBool() || !input.get("port").isNumber() ||
        std::floor(input.get("port").n) != input.get("port").n ||
        input.get("port").n < 1 || input.get("port").n > 65535) {
        WinGuard lk(mu_);
        Json r = Json::object(); r["ok"] = false; r["state"] = getCaptureStateLocked(); r["error"] = "采集端口须为 1–65535 的整数。"; return r;
    }

    Json target = NormalizeCapture(input);
    Json before;
    {
        WinGuard lk(mu_);
        before = captureCfg_;
    }

    bool shouldHandoff = target.get("enabled").b &&
                         input.get("replaceOther").asBool(false) &&
                         actualRelay.get("enabled").asBool(false);
    if (shouldHandoff) {
        Json pending = Json::object();
        pending["mode"] = "capture";
        pending["previous"] = before;
        if (!saveFn_ || !saveFn_("fh6PendingMode", pending)) {
            WinGuard lk(mu_);
            Json r = Json::object(); r["ok"] = false; r["state"] = getCaptureStateLocked(); r["error"] = "未能保存采集切换。"; return r;
        }
    }

    if (target != before) {
        if (!saveFn_ || !saveFn_("fh6Capture", target)) {
            if (shouldHandoff && saveFn_) saveFn_("fh6PendingMode", Json(nullptr));
            WinGuard lk(mu_);
            Json r = Json::object(); r["ok"] = false; r["state"] = getCaptureStateLocked(); r["error"] = "无法保存 FH6 采集设置。"; return r;
        }
    }

    bool needAuth = false;
    bool needPortSwitch = false;
    bool immediateHandoffDone = false;
    int hid = 0;
    Json st;
    PublishCaptureFn cb;
    HANDLE oldTh = nullptr;
    HANDLE oldHoTh = nullptr;
    HANDLE dupPipe = nullptr;
    std::string portSwitchCmd;
    {
        WinGuard lk(mu_);
        if (shouldHandoff) {
            stopHandoffThreadLocked(oldHoTh);
            handoffActive_ = true;
            hid = ++handoffId_;
            handoffMode_ = "capture";
            handoffOther_ = "relay";
            handoffPrevious_ = before;
        }
        captureCfg_ = target;
        if (!target.get("enabled").b) {
            stopCaptureLocked(oldTh);
            capturePhase_ = "disabled";
            captureError_.clear();
        } else if (hPipe_ != INVALID_HANDLE_VALUE && target.get("port").asInt() != before.get("port").asInt()) {
            needPortSwitch = true;
            capturePhase_ = "starting";
            portSwitchCmd = std::to_string(++captureSerial_) + " " + std::to_string(target.get("port").asInt()) + "\n";
            DuplicateHandle(GetCurrentProcess(), hPipe_, GetCurrentProcess(), &dupPipe, 0, FALSE, DUPLICATE_SAME_ACCESS);
        } else if (hPipe_ == INVALID_HANDLE_VALUE && input.get("requestAuthorization").asBool(false)) {
            needAuth = true;
        } else if (hPipe_ == INVALID_HANDLE_VALUE && capturePhase_ == "disabled") {
            capturePhase_ = "permission-required";
        } else if (hid > 0 && hPipe_ != INVALID_HANDLE_VALUE &&
                   (capturePhase_ == "waiting" || capturePhase_ == "capturing")) {
            // Capture is already running on the same port under a dual-enabled config -> complete handoff immediately
            immediateHandoffDone = true;
        }
        st = getCaptureStateLocked();
        cb = onCapture_;
    }
    joinOrRetireThread(oldHoTh);
    joinOrRetireThread(oldTh);

    if (needPortSwitch) {
        bool ok = false;
        if (dupPipe && !portSwitchCmd.empty()) {
            OVERLAPPED ovW{};
            ovW.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD w = 0;
            if (WriteFile(dupPipe, portSwitchCmd.data(), static_cast<DWORD>(portSwitchCmd.size()), &w, &ovW)) {
                ok = (w == portSwitchCmd.size());
            } else if (GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ovW.hEvent, 1500) == WAIT_OBJECT_0) {
                    ok = (GetOverlappedResult(dupPipe, &ovW, &w, FALSE) != FALSE && w == portSwitchCmd.size());
                } else {
                    if (CancelIoEx(dupPipe, &ovW)) {
                        DWORD dummy = 0;
                        GetOverlappedResult(dupPipe, &ovW, &dummy, TRUE);
                    }
                }
            }
            CloseHandle(ovW.hEvent);
            CloseHandle(dupPipe);
        } else if (dupPipe) {
            CloseHandle(dupPipe);
        }
        if (!ok) {
            HANDLE failTh = nullptr;
            {
                WinGuard lk(mu_);
                stopCaptureLocked(failTh);
                capturePhase_ = "error";
                captureError_ = "无法切换 FH6 采集端口。";
                st = getCaptureStateLocked();
            }
            joinOrRetireThread(failTh);
            if (cb) cb(st);
            if (hid > 0) {
                finishHandoffOpLocked(hid, "无法切换 FH6 采集端口。");
                st = getCaptureState();
            }
            Json r = Json::object();
            r["ok"] = false;
            r["state"] = std::move(st);
            r["error"] = "无法切换 FH6 采集端口。";
            return r;
        }
    }

    if (needAuth) {
        startCaptureAuthorize();
        WinGuard lk(mu_);
        st = getCaptureStateLocked();
    } else if (cb) {
        cb(st);
    }

    if (immediateHandoffDone && hid > 0) {
        finishHandoffOpLocked(hid, "");
        st = getCaptureState();
    } else if (hid > 0) {
        // 30s managed timeout so capture handoff never stays stuck forever and exits cleanly on cancel/dispose
        WinGuard lk(mu_);
        if (!disposed_ && handoffActive_ && handoffId_ == hid) {
            if (stopHandoffEv_) ResetEvent(stopHandoffEv_);
            handoffThread_ = StartWinThread([this, hid] { watchCaptureHandoff(hid); });
        }
    }

    Json r = Json::object();
    r["ok"] = true;
    r["state"] = std::move(st);
    if (hid > 0) {
        Json h = Json::object(); h["mode"] = "capture"; h["id"] = hid;
        r["handoff"] = std::move(h);
    }
    return r;
}

}  // namespace sro
