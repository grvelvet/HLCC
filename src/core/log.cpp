#include "core/log.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace core {

namespace {
// Trivially-destructible Win32 SRWLOCK and fixed buffer avoid static-dtor UAF
// and winpthreads lazy init under the OS Loader Lock.
SRWLOCK g_logLock = SRWLOCK_INIT;
bool g_debugLogEnabled = false;
wchar_t g_logExeDirW[MAX_PATH * 2]{};
bool g_logOpened = false;
} // namespace

void SetLogContext(bool enabled, const std::string& exeDir) {
    std::wstring wdir = PathFromUtf8(exeDir).wstring();
    AcquireSRWLockExclusive(&g_logLock);
    g_debugLogEnabled = enabled;
    size_t n = std::min(wdir.size(), std::size(g_logExeDirW) - 1);
    if (n > 0) std::wmemcpy(g_logExeDirW, wdir.data(), n);
    g_logExeDirW[n] = L'\0';
    ReleaseSRWLockExclusive(&g_logLock);
}

void LogMsg(const char* fmt, ...) {
    AcquireSRWLockShared(&g_logLock);
    bool enabled = g_debugLogEnabled && g_logExeDirW[0] != L'\0';
    ReleaseSRWLockShared(&g_logLock);
    if (!enabled || !fmt) return;

    char msgBuf[2048];
    va_list ap;
    va_start(ap, fmt);
    int written = std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, ap);
    va_end(ap);
    if (written < 0) return;

    AcquireSRWLockExclusive(&g_logLock);
    if (!g_debugLogEnabled || g_logExeDirW[0] == L'\0') {
        ReleaseSRWLockExclusive(&g_logLock);
        return;
    }
    std::wstring dirW(g_logExeDirW);
    std::wstring hlccDir = dirW + L"\\hlcc";
    DWORD attr = GetFileAttributesW(hlccDir.c_str());
    std::wstring logPath = (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
        ? (hlccDir + L"\\subtitles_debug.log")
        : (dirW + L"\\subtitles_debug.log");
    FILE* f = _wfopen(logPath.c_str(), g_logOpened ? L"a" : L"w");
    if (f) {
        g_logOpened = true;
        std::fputs(msgBuf, f);
        std::fputc('\n', f);
        std::fclose(f);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string WideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::filesystem::path PathFromUtf8(std::string_view utf8Path) {
    if (utf8Path.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8Path.data(),
                                static_cast<int>(utf8Path.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) {
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, utf8Path.data(), static_cast<int>(utf8Path.size()), nullptr, 0);
    }
    if (n <= 0) return std::filesystem::path(utf8Path);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(cp, flags, utf8Path.data(), static_cast<int>(utf8Path.size()), w.data(), n);
    return std::filesystem::path(std::move(w));
}

std::string ParseCmdlineGameDir() {
    const char* cmd = GetCommandLineA();
    if (!cmd) return "valve";
    const char* p = cmd;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (_strnicmp(p, "-game", 5) == 0 && (p[5] == ' ' || p[5] == '\t')) {
            p += 5;
            while (*p == ' ' || *p == '\t') p++;
            bool q = (*p == '"');
            if (q) p++;
            std::string val;
            while (*p && (q ? (*p != '"') : (*p != ' ' && *p != '\t'))) {
                val.push_back(*p++);
            }
            if (q && *p == '"') p++;
            if (!val.empty()) return val;
            continue;
        }
        if (*p == '"') {
            p++;
            while (*p && *p != '"') p++;
            if (*p == '"') p++;
        } else {
            while (*p && *p != ' ' && *p != '\t') p++;
        }
    }
    return "valve";
}

} // namespace core
