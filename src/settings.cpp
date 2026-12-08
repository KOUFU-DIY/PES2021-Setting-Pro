#include "settings.h"
#include "mapping.h"
#include <shlobj.h>

std::wstring DefaultSettingsPath()
{
    // The game and the official tool both use the user's Documents folder (CSIDL_PERSONAL).
    std::wstring docs;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &p)) && p) docs = p;
    if (p) CoTaskMemFree(p);
    return docs + L"\\KONAMI\\eFootball PES 2021 SEASON UPDATE\\settings.dat";
}

void InitDefaultSettings(SettingsData& s)
{
    memset(&s, 0, sizeof s);
    s.magic = kSettingsMagic;
    s.version = kSettingsVersion;
    // The game's own defaults without "use XInput" (0x010): this tool seats the pads by their DirectInput GUIDs,
    // which the game does not look at in XInput mode.
    s.flags = 0x476 & ~(uint32_t)F_XINPUT;
    s.width = 1920;
    s.height = 1080;
    s.legacy14 = 2;
    s.soundBuffer = 0;
    s.udpPort[0] = 5739;
    s.udpPort[1] = 5740;
    memcpy(s.hid[0].rule, DefaultKeyRules(), sizeof s.hid[0].rule);
}

bool SettingsValid(const SettingsData& s)
{
    return s.magic == kSettingsMagic && s.version == kSettingsVersion;
}

LoadResult LoadSettings(const std::wstring& path, SettingsData& s)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? LoadResult::Missing : LoadResult::IoError;
    }
    LARGE_INTEGER size = {};
    DWORD got = 0;
    SettingsData tmp;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart == sizeof tmp && ReadFile(h, &tmp, sizeof tmp, &got, nullptr) && got == sizeof tmp;
    CloseHandle(h);
    if (!ok || !SettingsValid(tmp)) return LoadResult::Invalid;
    s = tmp;
    return LoadResult::Ok;
}

bool SaveSettings(const std::wstring& path, const SettingsData& s, bool makeBackup, std::wstring& err)
{
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) SHCreateDirectoryExW(nullptr, path.substr(0, slash).c_str(), nullptr);

    if (makeBackup && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // ".orig.bak" is made once and never overwritten: the file as it was before this tool first touched it.
        CopyFileW(path.c_str(), (path + L".orig.bak").c_str(), TRUE);
        if (!CopyFileW(path.c_str(), (path + L".bak").c_str(), FALSE)) {
            err = L"无法备份原文件：" + WinErr(GetLastError());
            return false;
        }
    }

    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法写入设置文件：" + WinErr(GetLastError());
        return false;
    }
    DWORD put = 0;
    bool ok = WriteFile(h, &s, sizeof s, &put, nullptr) && put == sizeof s;
    DWORD e = GetLastError();
    CloseHandle(h);
    if (ok) {
        ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        e = GetLastError();
    }
    if (!ok) {
        DeleteFileW(tmp.c_str());
        err = L"无法写入设置文件：" + WinErr(e);
        return false;
    }
    return true;
}

uint64_t FileWriteTime(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA d = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
}
