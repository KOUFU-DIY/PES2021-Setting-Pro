// The "shortcuts" window: what can be asked for on a pad (LT, "back" and the right stick). There are no shortcuts
// on the keyboard: they would only work with this program's window in front, and whoever plays has the game there.
// It only says things. Unlike the windows of options.h it does not block the main window, and what it lists
// goes on working while it is open - so that one can read what the presses do and try them.
#pragma once
#include "common.h"

// What the window needs from the main window.
struct HelpHost {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr;
    bool dark = false;
    std::wstring fontFamily;
    bool holdRefresh = true;    // what can be asked for on a pad is on (Config::holdRefresh)
};

// Opens the window beside its owner; when it is open already, brings it to the front.
void ShowShortcuts(const HelpHost& host);
// Follows a switch between light and dark. Does nothing while the window is not open.
void ShortcutsTheme(bool dark);
