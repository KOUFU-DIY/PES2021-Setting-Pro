#include "log.h"
#include <cstdarg>
#include <shlobj.h>

namespace {

const LONGLONG kMaxSize = 1536 * 1024;
const char kBom[] = "\xEF\xBB\xBF";

HANDLE g_log = INVALID_HANDLE_VALUE;
std::wstring g_path;

std::string Utf8(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

void Put(const std::wstring& s)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    std::string bytes = Utf8(s);
    DWORD put = 0;
    WriteFile(g_log, bytes.data(), (DWORD)bytes.size(), &put, nullptr);
}

std::wstring Stamp()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"%04d-%02d-%02d %02d:%02d:%02d.%03d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}

std::wstring OldPath() { return AppDataDir() + L"\\log.old.txt"; }

// Appends a file's content to `out`, without a leading byte order mark.
void AppendFile(HANDLE out, const std::wstring& path)
{
    HANDLE in = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return;
    char buf[65536];
    DWORD got = 0, put = 0;
    bool first = true;
    while (ReadFile(in, buf, sizeof buf, &got, nullptr) && got) {
        DWORD skip = (first && got >= 3 && memcmp(buf, kBom, 3) == 0) ? 3 : 0;
        WriteFile(out, buf + skip, got - skip, &put, nullptr);
        first = false;
    }
    CloseHandle(in);
}

} // namespace

std::wstring LogFilePath() { return AppDataDir() + L"\\log.txt"; }

void LogOpen(const std::wstring& what)
{
    if (g_log != INVALID_HANDLE_VALUE) return;
    g_path = LogFilePath();
    WIN32_FILE_ATTRIBUTE_DATA d = {};
    bool exists = GetFileAttributesExW(g_path.c_str(), GetFileExInfoStandard, &d) != 0;
    if (exists && (((LONGLONG)d.nFileSizeHigh << 32) | d.nFileSizeLow) > kMaxSize) {
        MoveFileExW(g_path.c_str(), OldPath().c_str(), MOVEFILE_REPLACE_EXISTING);
        exists = false;
    }
    // Append mode with sharing: a command run from a .bat can log while the window is open.
    g_log = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_log == INVALID_HANDLE_VALUE) return;
    if (!exists) {
        DWORD put = 0;
        WriteFile(g_log, kBom, 3, &put, nullptr);
    }
    Put(L"\r\n");
    Log(L"======== PES2021 Settings Pro %s 启动（%s），进程 %lu ========", APP_VERSION, what.c_str(), GetCurrentProcessId());
}

void Log(const wchar_t* fmt, ...)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    wchar_t buf[4096];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    Put(Stamp() + buf + L"\r\n");
}

void LogText(const std::wstring& headline, const std::wstring& block)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    std::wstring out = Stamp() + headline + L"\r\n";
    size_t pos = 0;
    while (pos < block.size()) {
        size_t end = block.find(L'\n', pos);
        if (end == std::wstring::npos) end = block.size();
        std::wstring line = block.substr(pos, end - pos);
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        out += L"    " + line + L"\r\n";
        pos = end + 1;
    }
    Put(out);
}

std::wstring ExportLog()
{
    std::wstring desktop;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p)) && p) desktop = p;
    if (p) CoTaskMemFree(p);
    if (desktop.empty()) desktop = AppDataDir();

    SYSTEMTIME t;
    GetLocalTime(&t);
    std::wstring dest = desktop + Fmt(L"\\PES2021SettingsPro-log-%04d%02d%02d-%02d%02d%02d.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    HANDLE out = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return L"";
    DWORD put = 0;
    WriteFile(out, kBom, 3, &put, nullptr);
    AppendFile(out, OldPath());
    AppendFile(out, LogFilePath());
    CloseHandle(out);
    return dest;
}
