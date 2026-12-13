// Shared includes and small helpers.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "version.h"

#define APP_VERSION L"" APP_VERSION_TEXT

inline bool GuidEq(const GUID& a, const GUID& b) { return memcmp(&a, &b, sizeof(GUID)) == 0; }
inline bool GuidIsNull(const GUID& g) { static const GUID zero = {}; return GuidEq(g, zero); }

// XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX (upper case, no braces)
std::wstring GuidStr(const GUID& g);
bool GuidParse(const std::wstring& s, GUID& g);

std::wstring Fmt(const wchar_t* fmt, ...);
// A string of the game (UTF-8, ending at the first zero byte or after `size` bytes) as text, and text as UTF-8.
std::wstring FromUtf8(const char* bytes, size_t size);
std::string ToUtf8(const std::wstring& text);
std::wstring WinErr(DWORD code);

// Folder for this tool's own files (%APPDATA%\PES2021SettingsPro), created on demand.
std::wstring AppDataDir();
