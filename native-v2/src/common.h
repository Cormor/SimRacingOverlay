#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace sro {

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

inline std::string ToLowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

inline std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    return s;
}

inline int64_t NowEpochMs() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    // Windows epoch (1601) to Unix epoch (1970) = 116444736000000000 100ns ticks
    return static_cast<int64_t>((uli.QuadPart - 116444736000000000ULL) / 10000ULL);
}

inline double NowMonotonicMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

inline std::string BytesToHexLower(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

inline std::string RandomHex(size_t numBytes) {
    std::vector<uint8_t> buf(numBytes);
    NTSTATUS st = BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st != 0) {
        // Fallback mix if CNG RNG ever fails unexpectedly
        LARGE_INTEGER pc{};
        QueryPerformanceCounter(&pc);
        uint64_t seed = static_cast<uint64_t>(pc.QuadPart) ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 32) ^ GetTickCount64();
        for (size_t i = 0; i < buf.size(); ++i) {
            seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
            buf[i] = static_cast<uint8_t>(seed & 0xFF);
        }
    }
    return BytesToHexLower(buf.data(), buf.size());
}

inline bool Sha256Bytes(const uint8_t* data, size_t len, uint8_t out[32], std::string* outHexLower = nullptr) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
            // Chunk in <= 64MB blocks so ULONG never overflows
            ok = true;
            size_t off = 0;
            while (off < len) {
                ULONG chunk = static_cast<ULONG>(std::min<size_t>(len - off, 64u * 1024u * 1024u));
                if (BCryptHashData(hHash, const_cast<PUCHAR>(data + off), chunk, 0) != 0) {
                    ok = false;
                    break;
                }
                off += chunk;
            }
            if (ok && BCryptFinishHash(hHash, out, 32, 0) == 0) {
                if (outHexLower) *outHexLower = BytesToHexLower(out, 32);
            } else {
                ok = false;
            }
            BCryptDestroyHash(hHash);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

inline std::string Sha256Hex(const std::string& s) {
    uint8_t digest[32]{};
    std::string hex;
    if (Sha256Bytes(reinterpret_cast<const uint8_t*>(s.data()), s.size(), digest, &hex)) return hex;
    return {};
}

inline bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline bool DirExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

inline bool EnsureParentDir(const std::wstring& path) {
    auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return true;
    std::wstring parent = path.substr(0, slash);
    if (parent.empty() || DirExists(parent)) return true;
    int r = SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

inline bool EnsureDir(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (DirExists(dir)) return true;
    int r = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

// Identifies symlink or directory junction (used when skipping reparse points during recursive directory cleanup).
inline bool IsSymlinkOrJunction(const std::wstring& path) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(path.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) return false;
    return fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK || fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT;
}

// Sanity check for local paths without blocking legitimate user junctions, symlinks,
// NTFS volume mount points, OneDrive Cloud Files, or Windows Compact OS (WOF) files.
inline bool IsPlainPathNoReparse(const std::wstring& path) {
    if (path.empty()) return false;
    wchar_t full[MAX_PATH * 4]{};
    DWORD n = GetFullPathNameW(path.c_str(), ARRAYSIZE(full), full, nullptr);
    return n > 0 && n < ARRAYSIZE(full);
}

inline bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes = 32u * 1024u * 1024u) {
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0 || static_cast<uint64_t>(sz.QuadPart) > maxBytes) {
        CloseHandle(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t off = 0;
    while (off < out.size()) {
        DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - off, 16u * 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(f, out.data() + off, want, &got, nullptr) || got == 0) {
            CloseHandle(f);
            out.clear();
            return false;
        }
        off += got;
    }
    CloseHandle(f);
    return true;
}

inline bool ReadFileText(const std::wstring& path, std::string& out, size_t maxBytes = 16u * 1024u * 1024u) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, maxBytes)) return false;
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

inline bool WriteFileAtomic(const std::wstring& path, const void* data, size_t len, bool requirePlain = true) {
    if (requirePlain && !IsPlainPathNoReparse(path)) return false;
    if (!EnsureParentDir(path)) return false;
    std::wstring tmp = path + L"." + Utf8ToWide(RandomHex(8)) + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t off = 0;
    bool ok = true;
    while (off < len) {
        DWORD want = static_cast<DWORD>(std::min<size_t>(len - off, 16u * 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(f, ptr + off, want, &written, nullptr) || written != want) {
            ok = false;
            break;
        }
        off += written;
    }
    if (ok) FlushFileBuffers(f);
    CloseHandle(f);
    if (ok) {
        if (requirePlain && !IsPlainPathNoReparse(path)) {
            ok = false;
        } else {
            bool moved = false;
            for (int attempt = 0; attempt < 5; ++attempt) {
                if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    moved = true;
                    break;
                }
                DWORD err = GetLastError();
                if (err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION) break;
                Sleep(25 * (attempt + 1));
            }
            if (!moved) ok = false;
        }
    }
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

inline bool WriteTextAtomic(const std::wstring& path, const std::string& text, bool requirePlain = true) {
    return WriteFileAtomic(path, text.data(), text.size(), requirePlain);
}

inline std::wstring GetUserProfileDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, ARRAYSIZE(buf));
    if (n > 0 && n < ARRAYSIZE(buf)) return std::wstring(buf, n);
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, SHGFP_TYPE_CURRENT, buf))) {
        return std::wstring(buf);
    }
    return {};
}

inline std::wstring GetSharedProfileDir() {
    std::wstring home = GetUserProfileDir();
    if (home.empty()) return {};
    return home + L"\\.lixing\\SimRacingOverlay";
}

inline std::wstring GetLocalAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buf))) {
        return std::wstring(buf);
    }
    return {};
}

inline std::wstring FormatIsoUtcNow() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    wchar_t buf[64]{};
    swprintf_s(buf, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

inline std::wstring GetSelfExePath() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : std::wstring();
}

inline std::wstring GetSelfExeDir() {
    std::wstring exe = GetSelfExePath();
    auto slash = exe.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? exe.substr(0, slash) : std::wstring();
}

}  // namespace sro
