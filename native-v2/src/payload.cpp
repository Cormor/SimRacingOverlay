#include "payload.h"
#include "common.h"

#include "LzmaDec.h"

#include <cstdlib>
#include <cstring>
#include <vector>

namespace sro {

namespace {

void* LzmaAlloc(ISzAllocPtr, size_t size) { return std::malloc(size); }
void LzmaFree(ISzAllocPtr, void* addr) { std::free(addr); }
constexpr ISzAlloc kLzmaAlloc = {LzmaAlloc, LzmaFree};

bool IsSafeRelativePayloadPath(const std::string& rel) {
    if (rel.empty() || rel.size() > 240) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (rel.find(':') != std::string::npos) return false;
    size_t start = 0;
    while (start <= rel.size()) {
        size_t sep = rel.find_first_of("/\\", start);
        std::string part = (sep == std::string::npos) ? rel.substr(start) : rel.substr(start, sep - start);
        if (part.empty() || part == "." || part == "..") return false;
        for (unsigned char c : part) {
            if (c < 0x20 || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') return false;
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return true;
}

uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadLE64(const uint8_t* p) {
    return static_cast<uint64_t>(ReadLE32(p)) | (static_cast<uint64_t>(ReadLE32(p + 4)) << 32);
}

// Decompress LZMA_ALONE payload: 5-byte props + 8-byte uncompressed size + raw LZMA1 stream
bool DecompressLzmaAlone(const uint8_t* src, size_t srcLen, size_t expectedSize, std::vector<uint8_t>& out) {
    if (srcLen <= LZMA_PROPS_SIZE + 8) return false;
    out.resize(expectedSize);
    SizeT destLen = expectedSize;
    SizeT inLen = srcLen - (LZMA_PROPS_SIZE + 8);
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    SRes res = LzmaDecode(
        out.data(), &destLen,
        src + LZMA_PROPS_SIZE + 8, &inLen,
        src, LZMA_PROPS_SIZE,
        LZMA_FINISH_END, &status, &kLzmaAlloc);
    if (res != SZ_OK || destLen != expectedSize) {
        out.clear();
        return false;
    }
    return true;
}

void CopyDefaultIfMissing(const std::wstring& srcFile, const std::wstring& dstFile) {
    if (FileExists(dstFile) || !FileExists(srcFile)) return;
    std::vector<uint8_t> bytes;
    if (ReadFileBytes(srcFile, bytes, 4u * 1024u * 1024u)) {
        WriteFileAtomic(dstFile, bytes.data(), bytes.size(), true);
    }
}

void RemoveDirectoryRecursiveBestEffort(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirectoryRecursiveBestEffort(full);
            } else {
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

void CleanupOldAppDirs(const std::wstring& appsBase, const std::wstring& keepName) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((appsBase + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (_wcsicmp(fd.cFileName, keepName.c_str()) == 0) continue;
        std::wstring name = fd.cFileName;
        bool hex16 = (name.size() == 16);
        for (wchar_t c : name) {
            if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) { hex16 = false; break; }
        }
        if (hex16) RemoveDirectoryRecursiveBestEffort(appsBase + L"\\" + name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

}  // namespace

ExtractedPayload ExtractAndPreparePayload(
    HMODULE mod,
    int resId,
    const std::wstring& overrideAppDir,
    const std::wstring& overrideDataDir) {
    ExtractedPayload out;
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!res) { out.error = "找不到内嵌资源包"; return out; }
    HGLOBAL loaded = LoadResource(mod, res);
    if (!loaded) { out.error = "无法加载内嵌资源包"; return out; }
    const uint8_t* raw = static_cast<const uint8_t*>(LockResource(loaded));
    DWORD rawSize = SizeofResource(mod, res);
    // Header layout:
    //  0..3   : "SRO2" (LZMA1 solid archive)
    //  4..7   : uint32 formatVersion (2)
    //  8..15  : uint64 uncompressedBytes
    // 16..47  : 32-byte SHA-256 of uncompressed archive
    // 48..end : LZMA_ALONE compressed archive bytes
    if (!raw || rawSize <= 48 || std::memcmp(raw, "SRO2", 4) != 0) {
        out.error = "内嵌资源包头部无效";
        return out;
    }
    uint32_t fmtVer = ReadLE32(raw + 4);
    uint64_t uncompSize = ReadLE64(raw + 8);
    if (fmtVer != 2 || uncompSize == 0 || uncompSize > 64ull * 1024ull * 1024ull) {
        out.error = "内嵌资源包格式或大小无效";
        return out;
    }
    const uint8_t* expectedSha = raw + 16;
    out.sha256Hex = BytesToHexLower(expectedSha, 32);
    std::wstring shortHash = Utf8ToWide(out.sha256Hex.substr(0, 16));

    std::wstring appsBase;
    if (!overrideAppDir.empty()) {
        out.appRoot = overrideAppDir;
    } else {
        std::wstring localApp = GetLocalAppDataDir();
        if (localApp.empty()) { out.error = "无法定位 LocalAppData 目录"; return out; }
        appsBase = localApp + L"\\Lixing\\SimRacingOverlay\\app";
        out.appRoot = appsBase + L"\\" + shortHash;
    }

    if (!overrideDataDir.empty()) {
        out.dataRoot = overrideDataDir;
    } else {
        out.dataRoot = GetSharedProfileDir();
        if (out.dataRoot.empty()) { out.error = "无法定位用户配置目录"; return out; }
    }

    if (!EnsureDir(out.appRoot)) {
        out.error = "无法创建运行缓存目录";
        return out;
    }

    std::wstring markerFile = out.appRoot + L"\\.payload_verified";
    std::string markerText;
    bool alreadyExtracted = ReadFileText(markerFile, markerText, 256) &&
                            markerText == out.sha256Hex &&
                            FileExists(out.appRoot + L"\\runtime\\SimRacingBridge.exe") &&
                            FileExists(out.appRoot + L"\\runtime\\SimRacingHorizonLocalCopy.exe") &&
                            FileExists(out.appRoot + L"\\runtime\\SimRacingOpenXR.dll") &&
                            FileExists(out.appRoot + L"\\runtime\\SimRacingOpenXR.json") &&
                            FileExists(out.appRoot + L"\\manager.html") &&
                            FileExists(out.appRoot + L"\\src\\vendor\\lixing-components\\components.js");

    if (!alreadyExtracted) {
        std::vector<uint8_t> archive;
        if (!DecompressLzmaAlone(raw + 48, rawSize - 48, static_cast<size_t>(uncompSize), archive)) {
            out.error = "解压内嵌 LZMA 资源失败";
            return out;
        }
        uint8_t actualSha[32]{};
        if (!Sha256Bytes(archive.data(), archive.size(), actualSha) ||
            std::memcmp(actualSha, expectedSha, 32) != 0) {
            out.error = "内嵌资源完整性校验失败";
            return out;
        }

        size_t pos = 0;
        if (archive.size() < 4) { out.error = "归档数据截断"; return out; }
        uint32_t fileCount = ReadLE32(archive.data());
        pos = 4;
        if (fileCount == 0 || fileCount > 4096) { out.error = "归档文件数无效"; return out; }

        for (uint32_t i = 0; i < fileCount; ++i) {
            if (pos + 2 > archive.size()) { out.error = "归档条目头截断"; return out; }
            uint16_t pathLen = static_cast<uint16_t>(archive[pos] | (archive[pos + 1] << 8));
            pos += 2;
            if (pos + pathLen + 4 > archive.size()) { out.error = "归档路径截断"; return out; }
            std::string rel(reinterpret_cast<const char*>(archive.data() + pos), pathLen);
            pos += pathLen;
            uint32_t dataLen = ReadLE32(archive.data() + pos);
            pos += 4;
            if (pos + dataLen > archive.size()) { out.error = "归档文件内容截断"; return out; }
            if (!IsSafeRelativePayloadPath(rel)) { out.error = "归档包含非法路径"; return out; }

            std::wstring relW = Utf8ToWide(rel);
            for (wchar_t& c : relW) if (c == L'/') c = L'\\';
            std::wstring dst = out.appRoot + L"\\" + relW;
            if (!WriteFileAtomic(dst, archive.data() + pos, dataLen, true)) {
                out.error = "写入解压文件失败: " + rel;
                return out;
            }
            pos += dataLen;
        }
        if (!WriteTextAtomic(markerFile, out.sha256Hex, false)) {
            out.error = "无法写入资源校验标记";
            return out;
        }
    }

    if (!appsBase.empty()) {
        CleanupOldAppDirs(appsBase, shortHash);
    }

    EnsureDir(out.appRoot + L"\\runtime");
    EnsureDir(out.appRoot + L"\\runtime\\updates");
    EnsureDir(out.dataRoot);
    EnsureDir(out.dataRoot + L"\\runtime");
    EnsureDir(out.dataRoot + L"\\runtime\\desktop-profile");
    EnsureDir(out.dataRoot + L"\\runtime\\updates");
    EnsureDir(out.dataRoot + L"\\assets");
    EnsureDir(out.dataRoot + L"\\assets\\wheel-packs");
    EnsureDir(out.dataRoot + L"\\assets\\modules");
    EnsureDir(out.dataRoot + L"\\assets\\components");

    CopyDefaultIfMissing(out.appRoot + L"\\defaults\\settings.json", out.dataRoot + L"\\settings.json");
    CopyDefaultIfMissing(out.appRoot + L"\\defaults\\desktop.json", out.dataRoot + L"\\runtime\\desktop.json");
    CopyDefaultIfMissing(out.appRoot + L"\\defaults\\layout.json", out.dataRoot + L"\\assets\\layout.json");

    std::string ver;
    if (ReadFileText(out.appRoot + L"\\VERSION", ver, 64)) {
        while (!ver.empty() && (ver.back() == '\r' || ver.back() == '\n' || ver.back() == ' ')) ver.pop_back();
    }
    out.version = ver.empty() ? "1.9.2" : ver;
    out.ok = true;
    return out;
}

}  // namespace sro
