// A plain text log of what the tool saw and did, for diagnosing problems on someone else's machine.
// File: %APPDATA%\PES2021SettingsPro\log.txt (UTF-8). It is kept below about 1.5 MB; the previous part is log.old.txt.
#pragma once
#include "common.h"

// Starts a session. `what` says how the tool was started (window, command).
void LogOpen(const std::wstring& what);
// One timestamped line.
void Log(const wchar_t* fmt, ...);
// A timestamped headline followed by an indented block of text.
void LogText(const std::wstring& headline, const std::wstring& block);
std::wstring LogFilePath();
// Copies the whole log (old part first) to the desktop under a dated name. Returns the new file's path, empty on failure.
std::wstring ExportLog();
