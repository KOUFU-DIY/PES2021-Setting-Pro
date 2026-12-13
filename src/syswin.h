// The "system settings" window: the options of the game's own system settings - what is shown on the match
// screen, the volumes, the speed of a match - changed in the running game or, while none runs, in its system save
// (sysdata.h). Unlike the windows of options.h it does not block the main window: it can stay open during a match.
#pragma once
#include "common.h"
#include <functional>

class LiveGame;

struct SystemHost {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr;
    bool dark = false;
    std::wstring fontFamily;
    LiveGame* live = nullptr;           // the game to look for; null when the program is to leave the game alone
    std::wstring settingsFile;          // the settings file in use: the game's saves are next to it
    // The option "the radar colours go back to 'as the kits' whenever a match begins". The main window keeps it
    // and acts on it (WatchMatch in gui.cpp); here it is shown and switched.
    std::function<bool()> radarReset;
    std::function<void(bool)> setRadarReset;
    // The folder the game was last seen running from, for what is installed there; empty when it never was seen.
    std::function<std::wstring()> gameFolder;
};

// Opens the window, or brings it to the front when it is open.
void ShowSystemSettings(const SystemHost& host);
// Makes the open window follow a change of the theme.
void SystemSettingsTheme(bool dark);
