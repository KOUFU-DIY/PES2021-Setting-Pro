// The two windows beside the main one: "game settings" (display, keyboard, audio, online - what the other pages
// of the official Settings.exe do) and "buttons of a pad". The main window stays about pads; these are opened
// from it and block it while they are open.
#pragma once
#include "devices.h"
#include <functional>

// ---------------------------------------------------------------- button tables
// (plain functions, so that they can be checked without a window)

// The 24 button slots of settings.dat in the order they are shown, two columns of twelve, and their names.
// playStation: as a PlayStation pad has them printed on it (□ × ○ △, L1 L2 R1 R2) - the names of an Xbox pad
// otherwise, which is what the game's own settings program shows.
extern const int kSlotOrder[24];
const wchar_t* SlotName(int slot, bool playStation = false);

// What a rule stands for, in words: "按钮 4", "Z 轴 +", "苦力帽 ↑", the name of a key, "未设置".
// hasAxis: the axes of the pad the rule belongs to (PadDevice::hasAxis); null when they are not known.
std::wstring RuleText(HidRule rule, const bool* hasAxis);
// The key of a WM_KEYDOWN the way the game stores it (a DirectInput key code); 0 when the key has none.
uint8_t KeyCodeFromMessage(WPARAM key, LPARAM info);
std::wstring KeyName(uint8_t code);
// False for the keys the official program refuses as well: Esc, Enter, Space, the Windows keys and the keys that
// switch something (Caps Lock, Num Lock, Scroll Lock, the Japanese input keys).
bool KeyAssignable(uint8_t code);
// The control that was pressed between two readings of a pad: a button that went down, the hat pushed into a
// direction, an axis that is far out to a side where it was not before. False when there is none.
bool PressedControl(const PadState& before, const PadState& now, const bool hasAxis[8], HidRule& rule);
// Puts a rule into a slot. Another slot that had the same rule loses it, as in the official program.
void AssignRule(HidRule rules[24], int slot, HidRule rule);
// True when the control a rule stands for is held down in this reading of the pad: its button, the direction of
// its hat, its axis far out to its side. Never for a key or for "not assigned".
bool RuleHeld(HidRule rule, const PadState& state, const bool hasAxis[8]);

// What is held on a pad, seen through its button table: the functions whose controls are held, and the buttons
// and hat directions held that no function uses. Axes without a function are left out: one that rests at an end
// of its range - a trigger, on many pads - would count all the time.
struct HeldKeys {
    bool slot[24] = {};             // by button slot
    std::vector<HidRule> free;      // the controls nothing uses, as rules
};
HeldKeys HeldIn(const HidRule rules[24], const PadState& state, const bool hasAxis[8]);
bool SameHeld(const HeldKeys& a, const HeldKeys& b);

// Which pad the picture of the shortcuts window shows. held: for every pad what is held on it, as bits by button
// slot. now: the pad it shows (an index into `held`), -1 none. A pad keeps the picture as long as something is
// held on it; after that the first pad with something held gets it.
int PictureOwner(const std::vector<uint32_t>& held, int now);

// What is held on a pad, as far as the shortcuts on a pad go (PadTick in gui.cpp): two keys and one button of a
// few, with nothing else.
enum {
    HeldOther,      // one of the two keys is not down: nothing can come of it
    HeldBase,       // the two keys, and nothing else
    HeldCombo,      // the two keys and exactly one of the buttons, and nothing else
    HeldMore,       // the two keys and something that is not one of the buttons alone: nothing comes of that either
    HeldNothing,    // nothing at all (PadHeld never says so: whoever knows that the pad is at rest does)
};
// first, second: the slots of the two keys. buttons: the slots of the buttons that count, `count` of them.
// which: for HeldCombo, the place of the button in `buttons`.
int PadHeld(const HeldKeys& held, int first, int second, const int* buttons, int count, int& which);
// One pad's part in those shortcuts, from one look at it to the next.
struct PadPress {
    bool armed = false;         // at the last look the two keys were down by themselves, or nothing was: a button
                                // counts now
    bool blocked = false;       // nothing counts until one of the two keys was let go: the pad was seen at rest
                                // (HeldNothing), or without one of them (HeldOther - when whoever keeps this
                                // forgets it)
};
// held: what is held now. True when the button counts: it went down while the two keys were already down by
// themselves, or all three went down at once on a pad that was at rest. Not when something else was held before -
// LT and A, say, and then "back": that is no shortcut, it is somebody playing. A button that is held on counts
// once; for the next the pad has to go back to the two keys alone, or to rest.
bool PressCounts(PadPress& press, int held);
// One thing to show for what is held: a function ("A", "LT"; a stick or the d-pad with an arrow for where it is
// pushed: "左摇杆 ↖"), or a control without a function under its own name ("按钮 11").
struct KeyCap {
    std::wstring text;
    bool free = false;
};
// hasAxis: as for RuleText. playStation: as for SlotName.
std::vector<KeyCap> KeyCaps(const HeldKeys& held, const bool* hasAxis, bool playStation = false);

// ---------------------------------------------------------------- display and network

struct ScreenSize {
    uint32_t w, h;
};
// The sizes on offer, as the official program picks them: its own list and the modes of the primary display,
// from 1280x720 up to what the display shows now. Full screen only takes the display's modes.
std::vector<ScreenSize> ScreenSizes(bool fullScreen);
// "1920 × 1080（16:9）"
std::wstring ScreenSizeText(ScreenSize size);
// The size of the list to use in place of one that is not on it: none larger, of the same shape when there is
// one, and of those the largest. The smallest of the list when nothing fits. The list must not be empty.
ScreenSize NearestSize(const std::vector<ScreenSize>& list, ScreenSize size);
// True when a display is running in HDR right now. The option is only offered then.
bool HdrDisplayPresent();
// The official program takes 1025..65535.
bool UdpPortValid(uint32_t port);

// ---------------------------------------------------------------- the windows

// What the windows need from the main window.
struct OptionsHost {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr;
    bool dark = false;
    std::wstring fontFamily;
    PadInput* input = nullptr;
    // Where a change gets beyond the file, which is only said in the windows:
    bool gameFile = true;       // the file is the game's own (not one that was named on the command line)
    bool applyOnClose = false;  // button tables go to a running game when the window closes (else: with "apply")
    // The settings as they are now. Asked for every time, because the main window keeps working (a pad that is
    // plugged in gets its seat) while one of these windows is open.
    std::function<const SettingsData&()> current;
    // Applies a change to them and writes the file at once. False when the file could not be written.
    std::function<bool(const std::function<void(SettingsData&)>&)> edit;
};

struct OptionsResult {
    bool changed = false;       // something was changed (and written)
    bool buttons = false;       // ... and a button table was among it: a running game has to be told
};

// Both return when the window was closed.
OptionsResult RunGameSettings(const OptionsHost& host);
// padPath: device path of the pad, which is what stays the same while it is connected; the window looks up the
// controller it sits on every time. padName: what the main window calls it.
OptionsResult RunPadButtons(const OptionsHost& host, const std::wstring& padPath, const std::wstring& padName);
