// The "player data" window: the game's 32 sets of personal data - each a name and what its player has set for the
// way the game is played (how passes and shots are helped, what the cursor does, what is shown around it).
// Like the system settings window (syswin.h) it works on the running game or, while none runs, on the system
// save (sysdata.h), and does not block the main window.
#pragma once
#include "common.h"
#include <functional>

class LiveGame;

struct PlayersHost {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr;
    bool dark = false;
    std::wstring fontFamily;
    LiveGame* live = nullptr;           // the game to look for; null when the program is to leave the game alone
    std::wstring settingsFile;          // the settings file in use: the game's saves are next to it
    // Who plays with which set in the game right now, as the main window shows it: for each of the eight
    // controllers the set, 0..31, or -1. Asked for again and again while the window is open.
    std::function<void(int sets[8])> inUse;
    int first = -1;                     // the set to show when the window opens; -1 = one that is in use, else the game's main one
};

// Opens the window, or brings it to the front when it is open.
void ShowPlayerData(const PlayersHost& host);
// Makes the open window follow a change of the theme.
void PlayerDataTheme(bool dark);
