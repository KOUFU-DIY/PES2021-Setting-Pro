#include "common.h"
#include <cstdarg>
#include <cwchar>
#include <shlobj.h>

std::wstring GuidStr(const GUID& g)
{
    wchar_t b[48];
    swprintf(b, 48, L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        g.Data1, (unsigned)g.Data2, (unsigned)g.Data3,
        (unsigned)g.Data4[0], (unsigned)g.Data4[1], (unsigned)g.Data4[2], (unsigned)g.Data4[3],
        (unsigned)g.Data4[4], (unsigned)g.Data4[5], (unsigned)g.Data4[6], (unsigned)g.Data4[7]);
    return b;
}

bool GuidParse(const std::wstring& s, GUID& g)
{
    unsigned long d1 = 0;
    unsigned d2 = 0, d3 = 0, d4[8] = {};
    const wchar_t* p = s.c_str();
    if (*p == L'{') ++p;
    if (swscanf(p, L"%8lx-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x",
            &d1, &d2, &d3, &d4[0], &d4[1], &d4[2], &d4[3], &d4[4], &d4[5], &d4[6], &d4[7]) != 11)
        return false;
    g.Data1 = d1;
    g.Data2 = (unsigned short)d2;
    g.Data3 = (unsigned short)d3;
    for (int i = 0; i < 8; i++) g.Data4[i] = (unsigned char)d4[i];
    return true;
}

std::wstring Fmt(const wchar_t* fmt, ...)
{
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}

std::wstring FromUtf8(const char* bytes, size_t size)
{
    size_t length = 0;
    while (length < size && bytes[length]) length++;
    if (!length) return L"";
    std::wstring text(MultiByteToWideChar(CP_UTF8, 0, bytes, (int)length, nullptr, 0), L'\0');
    if (!text.empty()) MultiByteToWideChar(CP_UTF8, 0, bytes, (int)length, &text[0], (int)text.size());
    return text;
}

std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) return "";
    std::string bytes(WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr), '\0');
    if (!bytes.empty()) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &bytes[0], (int)bytes.size(), nullptr, nullptr);
    return bytes;
}

std::wstring WinErr(DWORD code)
{
    wchar_t* msg = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, (LPWSTR)&msg, 0, nullptr);
    std::wstring s = n ? std::wstring(msg, n) : std::wstring();
    if (msg) LocalFree(msg);
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ')) s.pop_back();
    return Fmt(L"%s (%lu)", s.c_str(), code);
}

std::wstring AppDataDir()
{
    // PES2021SETTINGSPRO_DATA overrides the location (portable use, tests).
    wchar_t custom[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"PES2021SETTINGSPRO_DATA", custom, _countof(custom));
    std::wstring dir;
    if (n > 0 && n < _countof(custom)) {
        dir = custom;
    } else {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) dir = p;
        if (p) CoTaskMemFree(p);
        if (dir.empty()) dir = L".";
        dir += L"\\PES2021SettingsPro";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}
