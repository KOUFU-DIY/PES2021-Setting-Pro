// The "shortcuts" window: what can be asked for on a pad (LT, "back" and a face button), and under the list a
// picture of a pad that shows where the buttons of the chosen row are and what is held on a pad right now.
// There are no shortcuts on the keyboard: they would only work with this program's window in front, and whoever
// plays has the game there.
// Unlike the windows of options.h it does not block the main window. While it is open, what is pressed on the
// pads is shown in it and not acted on (PadTick in gui.cpp): this is where one tries the presses.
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

// A pad, and what is held on it right now: bit n is the button of slot n (HeldIn in options.h), by the buttons the
// pad is set to.
struct HelpPad {
    std::wstring path;          // which pad it is
    std::wstring name;          // what it is called here, with its controller: "DualSense · 控制器 2"
    uint32_t held = 0;
};

// Opens the window beside its owner; when it is open already, brings it to the front.
void ShowShortcuts(const HelpHost& host);
// Follows a switch between light and dark. Does nothing while the window is not open.
void ShortcutsTheme(bool dark);
// Whether the window is open.
bool ShortcutsOpen();
// What is held on the pads now, for the picture. Does nothing while the window is not open.
void ShortcutsInput(const std::vector<HelpPad>& pads);
