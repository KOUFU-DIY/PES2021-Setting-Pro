// The "advanced settings" window, in four pages. The vibration: how hard, whose vibration a pad gets besides
// its own (that of its team-mates, of its opponents), and every connected pad in a row - how it is connected,
// its battery, a short shake that tells it from the others, the switch of its vibration. PS5 pads: what they
// show (ds5.h), and the switch that gives all of it to a PS5 pad on Bluetooth too (forward.h). Unlocked pads:
// the switch (unlock.h) and what it comes to. Co-op mode: the computer partners, the cursor, the limit of three
// a side (coop.h). Like the system settings window it does not block the main window: it can stay open during
// a match.
#pragma once
#include "devices.h"
#include "draw.h"
#include <functional>

// One connected pad, as the window shows it.
struct PadRow {
    std::wstring path;          // its device path
    std::wstring key;           // what it is known by where single pads are switched off (PadKey)
    std::wstring name;          // as the main window calls it
    uint16_t vid = 0, pid = 0;
    int seat = 0;               // the controller it sits on, 0 = none
    PadLink link = PadLink::Unknown;
    bool playStation = false, xbox = false, triggerMotors = false;
    PadBattery battery;
    uint16_t firmware = 0;
    // A PS5 pad on Bluetooth that this program reads and writes into the game (forward.h):
    bool forwarded = false;     // ... it takes vibration and lights right now
    std::wstring radioNote;     // ... what is in the way, in a few words; "" when nothing is, or nothing looks after it
    bool radioTrouble = false;  // ... and that is something wrong, not just something to wait for
};

// How co-op mode's changes stand in the running game (coop.h), in a few words. trouble: something that is wanted
// could not be done.
struct CoopNote {
    std::wstring text;
    bool trouble = false;
};

// What the window needs from the main window.
struct PadsHost {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr;
    bool dark = false;
    std::wstring fontFamily;
    Config* cfg = nullptr;                              // the options: whoever changes one calls `changed`
    std::function<std::vector<PadRow>()> pads;          // the pads that are connected now
    std::function<void()> changed;                      // an option was changed: it is to be saved and acted on
    std::function<void(const std::wstring&)> shake;     // a short shake for the pad with this device path
    std::function<CoopNote()> coop;                     // how co-op mode's changes stand in the game
};

// Opens the window, or brings it to the front when it is open.
void ShowPads(const PadsHost& host);
// Makes the open window follow a change of the theme.
void PadsTheme(bool dark);

// What the main window's list shows of a pad is drawn the same way here.
// A pad's battery, ending at `right`: a picture, how full it is, and a flash while it is charged. Returns where
// it begins; `right` when the pad tells nothing.
float DrawPadBattery(Canvas& c, float right, float cy, const PadBattery& battery);
// A word in a thin frame: how a pad is connected. Returns how wide it is.
float DrawPadTag(Canvas& c, float x, float cy, const wchar_t* text, Gdiplus::Color colour);
