// The two windows beside the main one. Like it, they are drawn by the program itself (draw.h) and have no child
// controls. What is on screen is laid out while painting: every control that is drawn records where it is, and
// the pointer is matched against that list.
// Every change goes to the main window at once, which writes settings.dat; there is no "OK" and no "cancel".
#include "options.h"
#include "draw.h"
#include "log.h"
#include "mapping.h"
#include <algorithm>
#include <dxgi1_6.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>

namespace {

// An axis reads 0..65535. It counts as pushed when it is more than 60 % of the way out to one side.
const long kAxisCentre = 32767, kAxisFar = 19660;

// The sizes the official program offers besides the modes of the display.
const ScreenSize kOfficialSizes[] = {
    { 1280, 720 },  { 1280, 768 },  { 1280, 800 },  { 1280, 960 },  { 1280, 1024 }, { 1360, 768 },  { 1366, 768 },  { 1400, 1050 },
    { 1440, 900 },  { 1600, 900 },  { 1600, 1200 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2048, 1536 }, { 2160, 1440 },
    { 2560, 1440 }, { 2560, 1600 }, { 2736, 1824 }, { 3000, 2000 }, { 3200, 1800 }, { 3840, 2160 },
};

bool SameSize(ScreenSize a, ScreenSize b) { return a.w == b.w && a.h == b.h; }

bool Listed(const std::vector<ScreenSize>& list, ScreenSize size)
{
    for (const ScreenSize& s : list)
        if (SameSize(s, size)) return true;
    return false;
}

} // namespace

// ---------------------------------------------------------------- button tables

// Left column, then right column, each from top to bottom - the arrangement of the official program.
const int kSlotOrder[24] = { 4, 6, 12, 14, 13, 15, 16, 18, 17, 19, 10, 9, 5, 7, 3, 0, 1, 2, 20, 22, 21, 23, 11, 8 };

const wchar_t* SlotName(int slot, bool playStation)
{
    static const wchar_t* const kNames[24] = {
        L"X", L"A", L"B", L"Y", L"LT", L"RT", L"LB", L"RB", L"开始", L"选择", L"L3", L"R3",
        L"十字键 ↑", L"十字键 ↓", L"十字键 ←", L"十字键 →", L"左摇杆 ↑", L"左摇杆 ↓", L"左摇杆 ←", L"左摇杆 →",
        L"右摇杆 ↑", L"右摇杆 ↓", L"右摇杆 ←", L"右摇杆 →",
    };
    // The first eight are the ones that are called differently on a PlayStation pad.
    static const wchar_t* const kPlayStation[8] = { L"□", L"×", L"○", L"△", L"L2", L"R2", L"L1", L"R1" };
    if (playStation && slot >= 0 && slot < 8) return kPlayStation[slot];
    return slot >= 0 && slot < 24 ? kNames[slot] : L"";
}

uint8_t KeyCodeFromMessage(WPARAM key, LPARAM info)
{
    // DirectInput's key codes are the keyboard's scan codes, with 0x80 added for the keys of the "extended" set.
    // Pause and Num Lock share a scan code, and for these two the flag is the other way round.
    if (key == VK_PAUSE) return 0xC5;
    if (key == VK_NUMLOCK) return 0x45;
    if (key == VK_CANCEL) return 0;     // Ctrl+Pause
    const unsigned scan = (unsigned)(info >> 16) & 0xFF;
    if (scan == 0 || scan > 0x7F) return 0;
    return (uint8_t)(scan | ((info & (1L << 24)) ? 0x80 : 0));
}

std::wstring KeyName(uint8_t code)
{
    if (code == 0xC5) return L"Pause";
    if (code == 0x45) return L"Num Lock";
    // The keys for music and volume: the keyboard layouts have no names for them.
    static const struct { uint8_t code; const wchar_t* name; } kMedia[] = {
        { 0x90, L"上一曲" }, { 0x99, L"下一曲" }, { 0xA0, L"静音" }, { 0xA2, L"播放/暂停" }, { 0xA4, L"停止播放" }, { 0xAE, L"音量 −" }, { 0xB0, L"音量 +" },
    };
    for (const auto& m : kMedia)
        if (m.code == code) return m.name;
    wchar_t name[64] = {}, plain[64] = {};
    const LONG scan = (LONG)(code & 0x7F) << 16;
    if (GetKeyNameTextW(scan | ((code & 0x80) ? (1L << 24) : 0), name, _countof(name)) > 0) {
        // Asked for a key of the extended set that it does not know, Windows answers with the plain key's name.
        if (!(code & 0x80) || GetKeyNameTextW(scan, plain, _countof(plain)) <= 0 || wcscmp(name, plain) != 0) return name;
    }
    return Fmt(L"键 %02X", (unsigned)code);
}

bool KeyAssignable(uint8_t code)
{
    // Esc, Enter, Space, Caps Lock, Num Lock, Scroll Lock, Kana, Kanji, Enter of the number pad, the Windows keys:
    // the list of the official program (KeyMapping.s_IgnoreKeyList).
    static const uint8_t kRefused[] = { 0x01, 0x1C, 0x39, 0x3A, 0x45, 0x46, 0x70, 0x94, 0x9C, 0xDB, 0xDC };
    if (code == 0) return false;
    for (uint8_t refused : kRefused)
        if (code == refused) return false;
    return true;
}

std::wstring RuleText(HidRule rule, const bool* hasAxis)
{
    static const wchar_t* const kAxis[8] = { L"X 轴", L"Y 轴", L"X 旋转", L"Y 旋转", L"滑块 1", L"滑块 2", L"Z 轴", L"Z 旋转" };
    switch (rule.type) {
    case 0x00:
        return Fmt(L"按钮 %u", (unsigned)rule.index);
    case 0x04:
    case 0x06: {
        const wchar_t* side = rule.type == 0x04 ? L"+" : L"−";
        // The number counts the axes the pad has, in the order of the table.
        int seen = 0;
        for (int a = 0; hasAxis && a < 8; a++) {
            if (!hasAxis[a]) continue;
            if (seen++ == rule.index) return Fmt(L"%s %s", kAxis[a], side);
        }
        return Fmt(L"轴 %u %s", (unsigned)rule.index, side);
    }
    case 0x0C: return L"苦力帽 ↑";
    case 0x0D: return L"苦力帽 ↓";
    case 0x0E: return L"苦力帽 ←";
    case 0x0F: return L"苦力帽 →";
    case 0x10: return KeyName(rule.index);
    }
    if (rule.type >= 0x11) return L"未设置";
    // The game knows more kinds than the official program ever writes; such a rule is shown as it is.
    return Fmt(L"其他（%02X %02X）", (unsigned)rule.type, (unsigned)rule.index);
}

bool PressedControl(const PadState& before, const PadState& now, const bool hasAxis[8], HidRule& rule)
{
    for (int b = 0; b < 128; b++) {
        if (now.button[b] && !before.button[b]) {
            rule = { 0x00, (uint8_t)b };
            return true;
        }
    }
    if (now.hat >= 0 && now.hat != before.hat) {
        static const uint8_t kHat[4] = { 0x0C, 0x0F, 0x0D, 0x0E };     // up, right, down, left
        rule = { kHat[now.hat & 3], 0 };
        return true;
    }
    // An axis that is far out to one side and was not there before. A trigger that rests at one end of its axis
    // is on that side all the time, so only its other side counts - which is where pressing it takes it.
    // Of several axes the one that is farthest out: a stick pushed up is rarely pushed straight up.
    int number = 0, best = -1;
    long bestOut = 0;
    bool bestPlus = false;
    for (int a = 0; a < 8; a++) {
        if (!hasAxis[a]) continue;
        const long out = now.axis[a] - kAxisCentre, was = before.axis[a] - kAxisCentre;
        const long distance = out < 0 ? -out : out;
        const bool wasThere = out > 0 ? was > kAxisFar : was < -kAxisFar;
        if (distance > kAxisFar && !wasThere && distance > bestOut) {
            best = number;
            bestOut = distance;
            bestPlus = out > 0;
        }
        number++;
    }
    if (best < 0) return false;
    rule = { (uint8_t)(bestPlus ? 0x04 : 0x06), (uint8_t)best };
    return true;
}

bool RuleHeld(HidRule rule, const PadState& state, const bool hasAxis[8])
{
    switch (rule.type) {
    case 0x00:
        return rule.index < 128 && state.button[rule.index];
    case 0x04:
    case 0x06: {
        int seen = 0;
        for (int a = 0; a < 8; a++) {
            if (!hasAxis[a]) continue;
            if (seen++ != rule.index) continue;
            const long out = state.axis[a] - kAxisCentre;
            return rule.type == 0x04 ? out > kAxisFar : out < -kAxisFar;
        }
        return false;
    }
    // A hat pushed in between two directions holds both.
    case 0x0C: return (state.hatWays & 1) != 0;
    case 0x0D: return (state.hatWays & 4) != 0;
    case 0x0E: return (state.hatWays & 8) != 0;
    case 0x0F: return (state.hatWays & 2) != 0;
    }
    return false;
}

void AssignRule(HidRule rules[24], int slot, HidRule rule)
{
    if (slot < 0 || slot >= 24) return;
    for (int i = 0; i < 24; i++)
        if (rules[i].type == rule.type && rules[i].index == rule.index) rules[i] = { 0xFF, 0 };
    rules[slot] = rule;
}

HeldKeys HeldIn(const HidRule rules[24], const PadState& state, const bool hasAxis[8])
{
    HeldKeys held;
    for (int i = 0; i < 24; i++) held.slot[i] = RuleHeld(rules[i], state, hasAxis);
    // A direction of the hat is the same control whatever number the rule carries.
    const auto used = [&](HidRule rule) {
        for (int i = 0; i < 24; i++)
            if (rules[i].type == rule.type && (rule.type != 0x00 || rules[i].index == rule.index)) return true;
        return false;
    };
    for (int b = 0; b < 128; b++) {
        const HidRule rule = { 0x00, (uint8_t)b };
        if (state.button[b] && !used(rule)) held.free.push_back(rule);
    }
    static const uint8_t kHat[4] = { 0x0C, 0x0F, 0x0D, 0x0E };     // up, right, down, left: the bits of PadState::hatWays
    for (int way = 0; way < 4; way++) {
        const HidRule rule = { kHat[way], 0 };
        if ((state.hatWays & (1 << way)) && !used(rule)) held.free.push_back(rule);
    }
    return held;
}

int PadHeld(const HeldKeys& held, int first, int second, const int* buttons, int count, int& which)
{
    which = 0;
    if (first < 0 || first >= 24 || second < 0 || second >= 24) return HeldOther;
    if (!held.slot[first] || !held.slot[second]) return HeldOther;
    if (!held.free.empty()) return HeldMore;
    int pressed = 0;
    for (int slot = 0; slot < 24; slot++) {
        if (!held.slot[slot] || slot == first || slot == second) continue;
        int place = -1;
        for (int b = 0; b < count; b++)
            if (buttons[b] == slot) place = b;
        if (place < 0) return HeldMore;         // any other control
        pressed++;
        which = place;
    }
    return pressed == 0 ? HeldBase : pressed == 1 ? HeldCombo : HeldMore;
}

int PictureOwner(const std::vector<uint32_t>& held, int now)
{
    if (now >= 0 && now < (int)held.size() && held[now]) return now;
    for (size_t i = 0; i < held.size(); i++)
        if (held[i]) return (int)i;
    return -1;
}

bool PressCounts(PadPress& press, int held)
{
    if (held == HeldNothing) press.blocked = false;
    const bool counts = held == HeldCombo && press.armed && !press.blocked;
    press.armed = held == HeldBase || held == HeldNothing;
    return counts;
}

bool SameHeld(const HeldKeys& a, const HeldKeys& b)
{
    if (memcmp(a.slot, b.slot, sizeof a.slot) != 0 || a.free.size() != b.free.size()) return false;
    for (size_t i = 0; i < a.free.size(); i++)
        if (a.free[i].type != b.free[i].type || a.free[i].index != b.free[i].index) return false;
    return true;
}

std::vector<KeyCap> KeyCaps(const HeldKeys& held, const bool* hasAxis, bool playStation)
{
    std::vector<KeyCap> caps;
    // The buttons in the order one names them, which is also the order the long presses are written in
    // ("LT + LB + 选择"): A B X Y, LT RT, LB RB, L3 R3, select, start.
    static const int kButtons[] = { 1, 2, 0, 3, 4, 5, 6, 7, 10, 11, 9, 8 };
    for (int slot : kButtons)
        if (held.slot[slot]) caps.push_back({ SlotName(slot, playStation), false });
    // The d-pad and the sticks have four slots each - up, down, left, right - and are shown as one thing that
    // points somewhere.
    static const struct { int first; const wchar_t* name; } kWays[] = { { 12, L"十字键" }, { 16, L"左摇杆" }, { 20, L"右摇杆" } };
    for (const auto& way : kWays) {
        const bool up = held.slot[way.first], down = held.slot[way.first + 1], left = held.slot[way.first + 2], right = held.slot[way.first + 3];
        if (!up && !down && !left && !right) continue;
        static const wchar_t* const kArrow[3][3] = { { L"↖", L"↑", L"↗" }, { L"←", L"", L"→" }, { L"↙", L"↓", L"↘" } };
        const wchar_t* arrow = kArrow[1 + (down ? 1 : 0) - (up ? 1 : 0)][1 + (right ? 1 : 0) - (left ? 1 : 0)];
        caps.push_back({ *arrow ? Fmt(L"%s %s", way.name, arrow) : std::wstring(way.name), false });
    }
    for (const HidRule rule : held.free) caps.push_back({ RuleText(rule, hasAxis), true });
    return caps;
}

// ---------------------------------------------------------------- display and network

std::vector<ScreenSize> ScreenSizes(bool fullScreen)
{
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    // What the primary display shows now: nothing larger is offered.
    ScreenSize limit = { 1280, 720 };
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
        limit.w = std::max<uint32_t>(limit.w, mode.dmPelsWidth);
        limit.h = std::max<uint32_t>(limit.h, mode.dmPelsHeight);
    }
    std::vector<ScreenSize> list;
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &mode); i++) {      // the same size comes once per refresh rate
        const ScreenSize size = { mode.dmPelsWidth, mode.dmPelsHeight };
        if (size.w >= 1280 && size.h >= 720 && !Listed(list, size)) list.push_back(size);
    }
    if (!fullScreen)
        for (const ScreenSize& size : kOfficialSizes)
            if (!Listed(list, size)) list.push_back(size);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const ScreenSize& s) { return s.w > limit.w || s.h > limit.h; }), list.end());
    if (list.empty()) list.push_back({ 1280, 720 });
    std::sort(list.begin(), list.end(), [](const ScreenSize& a, const ScreenSize& b) { return a.w != b.w ? a.w < b.w : a.h < b.h; });
    return list;
}

std::wstring ScreenSizeText(ScreenSize size)
{
    uint32_t a = size.w, b = size.h;
    while (b) {
        const uint32_t rest = a % b;
        a = b;
        b = rest;
    }
    if (!a) return Fmt(L"%u × %u", size.w, size.h);
    return Fmt(L"%u × %u（%u:%u）", size.w, size.h, size.w / a, size.h / a);
}

ScreenSize NearestSize(const std::vector<ScreenSize>& list, ScreenSize size)
{
    ScreenSize pick = list.front();
    for (const ScreenSize& s : list)
        if (s.w < pick.w || (s.w == pick.w && s.h < pick.h)) pick = s;
    uint64_t best = 0;
    for (const ScreenSize& s : list) {
        if (s.w > size.w || s.h > size.h) continue;
        // The area decides, and a size of the same shape beats every size of another shape.
        const bool sameShape = (uint64_t)s.w * size.h == (uint64_t)s.h * size.w;
        const uint64_t score = (uint64_t)s.w * s.h + (sameShape ? 1ull << 48 : 0);
        if (score > best) {
            best = score;
            pick = s;
        }
    }
    return pick;
}

bool HdrDisplayPresent()
{
    bool found = false;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) || !factory) return false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !found && factory->EnumAdapters1(a, &adapter) == S_OK; a++) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; !found && adapter->EnumOutputs(o, &output) == S_OK; o++) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc = {};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && output6) {
                // The colour space of a display that Windows drives in HDR.
                if (SUCCEEDED(output6->GetDesc1(&desc))) found = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                output6->Release();
            }
            output->Release();
        }
        adapter->Release();
    }
    factory->Release();
    return found;
}

bool UdpPortValid(uint32_t port)
{
    return port >= 1025 && port <= 65535;
}

// ---------------------------------------------------------------- the windows

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.Options";
enum : UINT_PTR { T_WATCH = 1, T_CARET, T_STATE, T_HELD };

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi
const float kW = 480, kSettingsH = 478, kPadH = 440;
const float kRow = 44;                          // a row of a form
const float kCell = 25;                         // a row of the button table
const float kGridH = 12 * kCell + 14;
const float kCardX = 12, kCardW = kW - 24;      // the card that holds a page's content
const float kLeft = 26, kRight = kW - 26;       // where its content begins and ends
const float kPageTop = 50;                      // "game settings": below the tabs

// Things that can be pointed at.
enum {
    O_NONE = 0, O_CLOSE, O_RESET, O_SOUND, O_SIZE, O_HDR, O_P2P, O_UDP_AUTO, O_VOICE,
    O_TAB = 20,             // + Page
    O_FULL = 30,            // + 0 window, 1 full screen
    O_FPS_GAME = 40,        // + 0 sixty, 1 thirty
    O_FPS_REPLAY = 50,      // the same
    O_VSYNC = 60,           // + 0 off, 1 and 2 the two ways of on
    O_BUFFER = 70,          // + 0..7
    O_PORT = 80,            // + 0, 1
    O_CELL = 100,           // + button slot 0..23
};
enum Page { PageDisplay, PageKeyboard, PageAudio, PageOnline, PageCount };

struct Win {
    const OptionsHost* host = nullptr;
    HWND hwnd = nullptr;
    int dpi = 96;
    bool pad = false;                   // the "buttons of a pad" window; otherwise "game settings"
    std::wstring padPath, padPort, padName;     // which pad: its device path, and the port it is plugged into
    int page = PageDisplay;
    bool done = false;
    OptionsResult result;

    struct Hit {
        Rc r;
        int id;
    };
    std::vector<Hit> hits;              // what the last paint put where
    int hover = O_NONE, pressed = O_NONE;
    bool tracking = false;

    int waiting = -1;                   // the button slot that takes the next key or control, -1 = none
    PadState base;                      // pad: its controls when the wait began; what was held then does not count
    bool hasBase = false;
    ULONGLONG resetAsked = 0;           // when "defaults" was clicked first; it takes a second click

    // What is held right now: the cells of those functions are lit, so that one sees where a press lands.
    HeldKeys held;                      // pad: on the pad the window is about
    bool keyDown[256] = {};             // keyboard: the keys that are down, by the code the game stores

    int port = -1;                      // the UDP port that is being typed, -1 = none
    std::wstring portText;
    bool portFresh = false;             // nothing was typed yet: the old number stands selected, and typing replaces it
    bool caretOn = false;

    std::wstring note;                  // one line about what just happened
    bool warn = false;                  // ... and it is a complaint
    int seenSlot = -1;                  // pad: the controller it sat on at the last look, to notice changes

    bool hdr = false;                   // a display runs in HDR
    std::vector<ScreenSize> sizes[2];   // the sizes on offer: window, full screen
    Rc sizeBox = {};                    // where the size is shown: its list opens below
};
Win* w = nullptr;

const SettingsData& Cur() { return w->host->current(); }

void Redraw()
{
    if (w->hwnd) InvalidateRect(w->hwnd, nullptr, FALSE);
}

void Say(const std::wstring& text, bool warn = false)
{
    w->note = text;
    w->warn = warn;
    Redraw();
}

// Makes a change through the main window, which writes the file. what: the change in words, for the log and
// for the line in the window. buttons: it is in a button table, which a running game can be given.
bool Change(const std::wstring& what, bool buttons, const std::function<void(SettingsData&)>& change)
{
    const SettingsData before = Cur();
    if (!w->host->edit(change)) {
        Log(L"设置窗口: %s —— 没有写进文件", what.c_str());
        Say(L"设置文件写不进去，这次改动没有保存。", true);
        return false;
    }
    if (memcmp(&before, &Cur(), sizeof before) == 0) return true;      // it was like that already
    Log(L"设置窗口: %s", what.c_str());
    w->result.changed = true;
    w->result.buttons = w->result.buttons || buttons;
    Say(L"已保存：" + what);
    return true;
}

// The pad the window is about, as it is connected now; null when it is not.
const PadDevice* Pad()
{
    const std::vector<PadDevice>& pads = w->host->input->Devices();
    for (const PadDevice& d : pads)
        if (!d.path.empty() && _wcsicmp(d.path.c_str(), w->padPath.c_str()) == 0) return &d;
    // Plugged in again, a pad can be a new device to Windows. It is still on its port, which is also how it finds
    // its controller again (Seats::ReturnSlot).
    for (const PadDevice& d : pads) {
        if (w->padPort.empty() || d.path.empty() || _wcsicmp(d.port.c_str(), w->padPort.c_str()) != 0) continue;
        w->padPath = d.path;
        return &d;
    }
    return nullptr;
}

// The controller it sits on, 1..8; 0 when it is not connected or has no controller.
int PadSlot()
{
    const PadDevice* pad = Pad();
    for (int n = 1; pad && n <= 8; n++)
        if (GuidEq(Cur().hid[n].guid, pad->instance)) return n;
    return 0;
}

// A slot's name as the window shows it: for a PlayStation pad, what is printed on such a pad.
const wchar_t* Slot(int slot)
{
    const PadDevice* pad = w->pad ? Pad() : nullptr;
    return SlotName(slot, pad && pad->playStation);
}

// ---------------------------------------------------------------- waiting for a key, typing a port

void StopWaiting()
{
    if (w->waiting < 0) return;
    w->waiting = -1;
    w->hasBase = false;
    KillTimer(w->hwnd, T_WATCH);
    Redraw();
}

void StartWaiting(int slot)
{
    StopWaiting();
    if (w->pad && !PadSlot()) return;
    w->waiting = slot;
    w->hasBase = false;
    if (w->pad) SetTimer(w->hwnd, T_WATCH, 30, nullptr);
    Say(Fmt(L"「%s」用哪个键？现在按%s。Esc 取消。", Slot(slot), w->pad ? L"手柄上的键，或推摇杆、扳机" : L"键盘上的键"));
}

// " …" to add to the news of a rule going into a slot, when another slot has that rule now and loses it.
std::wstring LoserNote(const HidRule rules[24], int slot, HidRule rule)
{
    for (int i = 0; i < 24; i++)
        if (i != slot && rules[i].type == rule.type && rules[i].index == rule.index) return Fmt(L"（原来用它的「%s」现在没有键了）", Slot(i));
    return L"";
}

// A key went down while a slot of the keyboard's table is waiting.
void TakeKey(WPARAM key, LPARAM info)
{
    const uint8_t code = KeyCodeFromMessage(key, info);
    if (!code) return;
    if (!KeyAssignable(code)) {
        Say(Fmt(L"「%s」不能用作按键（官方设置程序也不接受它），换一个。Esc 取消。", KeyName(code).c_str()), true);
        return;
    }
    const int slot = w->waiting;
    const HidRule rule = { 0x10, code };
    StopWaiting();
    Change(Fmt(L"%s = %s%s", Slot(slot), KeyName(code).c_str(), LoserNote(Cur().hid[0].rule, slot, rule).c_str()), true,
        [=](SettingsData& s) { AssignRule(s.hid[0].rule, slot, rule); });
}

// Looks at the pad while one of its slots is waiting.
void WatchPad()
{
    const PadDevice* pad = Pad();
    if (!pad || !PadSlot()) {
        StopWaiting();
        Say(pad ? L"这只手柄现在没有入座，按键没有改。" : L"手柄断开了，按键没有改。", true);
        return;
    }
    PadState now;
    if (!w->host->input->Read(pad->instance, now)) return;
    if (!w->hasBase) {
        w->base = now;
        w->hasBase = true;
        return;
    }
    HidRule rule;
    if (!PressedControl(w->base, now, pad->hasAxis, rule)) {
        // What was held when the wait began counts again once it was let go.
        for (int b = 0; b < 128; b++) w->base.button[b] = w->base.button[b] && now.button[b];
        if (now.hat < 0) w->base.hat = -1;
        for (int a = 0; a < 8; a++) {
            const long out = now.axis[a] - kAxisCentre;
            if (out <= kAxisFar && out >= -kAxisFar) w->base.axis[a] = now.axis[a];
        }
        return;
    }
    const int slot = w->waiting;
    const GUID instance = pad->instance;
    const std::wstring text = RuleText(rule, pad->hasAxis) + LoserNote(Cur().hid[PadSlot()].rule, slot, rule);
    StopWaiting();
    Change(Fmt(L"%s = %s", Slot(slot), text.c_str()), true, [=](SettingsData& s) {
        for (int n = 1; n <= 8; n++)
            if (GuidEq(s.hid[n].guid, instance)) AssignRule(s.hid[n].rule, slot, rule);
    });
}

// Looks at what is held on the pad, through DirectInput like WatchPad: what lights up is what the game will see.
void WatchHeld()
{
    HeldKeys now;
    const PadDevice* pad = Pad();
    const int n = PadSlot();
    PadState state;
    if (pad && n && w->host->input->Read(pad->instance, state)) now = HeldIn(Cur().hid[n].rule, state, pad->hasAxis);
    if (SameHeld(now, w->held)) return;
    w->held = now;
    Redraw();
}

// A key of the keyboard went down or up.
void TrackKey(WPARAM key, LPARAM info, bool down)
{
    const uint8_t code = KeyCodeFromMessage(key, info);
    if (!code || w->keyDown[code] == down) return;
    w->keyDown[code] = down;
    Redraw();
}

// True when the cell of a button slot is to be lit: what it is set to is held right now.
bool SlotLit(int slot)
{
    if (w->pad) return w->held.slot[slot];
    const HidRule rule = Cur().hid[0].rule[slot];
    return rule.type == 0x10 && w->keyDown[rule.index];
}

// What is held, in words, for the line below the table; empty when nothing is. warn: it is only something that
// no function uses.
std::wstring HeldNote(bool& warn)
{
    std::wstring names, loose;
    for (int i = 0; i < 24; i++) {
        if (!SlotLit(kSlotOrder[i])) continue;
        if (!names.empty()) names += L"、";
        names += Slot(kSlotOrder[i]);
    }
    const PadDevice* pad = w->pad ? Pad() : nullptr;
    for (const HidRule rule : w->held.free) loose += L"「" + RuleText(rule, pad ? pad->hasAxis : nullptr) + L"」";
    warn = names.empty() && !loose.empty();
    if (warn) return L"手柄上的" + loose + L"没有分配给任何功能。";
    if (names.empty()) return L"";
    return L"正在按：" + names + (loose.empty() ? L"" : L"；" + loose + L"没有分配给任何功能");
}

void BeginPort(int i)
{
    w->port = i;
    w->portText = Fmt(L"%u", Cur().udpPort[i]);
    w->portFresh = true;
    w->caretOn = true;
    SetTimer(w->hwnd, T_CARET, 530, nullptr);
    Say(L"输入 1025 ~ 65535 之间的端口。回车确认，Esc 取消。");
}

// Ends the typing of a port. keep: take what was typed, when it is a port that can be used.
void EndPort(bool keep)
{
    if (w->port < 0) return;
    const int i = w->port;
    const uint32_t value = w->portText.empty() ? 0 : wcstoul(w->portText.c_str(), nullptr, 10);
    w->port = -1;
    KillTimer(w->hwnd, T_CARET);
    if (!keep || value == Cur().udpPort[i]) {
        Say(L"");
    } else if (!UdpPortValid(value)) {
        Say(L"端口要在 1025 ~ 65535 之间，没有改。", true);
    } else if (value == Cur().udpPort[1 - i]) {
        Say(L"两个端口不能相同，没有改。", true);
    } else {
        Change(Fmt(L"UDP 端口 %d = %u", i + 1, value), false, [=](SettingsData& s) { s.udpPort[i] = value; });
    }
}

// ---------------------------------------------------------------- what a click does

void SetFlag(const wchar_t* what, uint32_t flag, bool on)
{
    if (((Cur().flags & flag) != 0) == on) return;
    Change(Fmt(L"%s = %s", what, on ? L"开" : L"关"), false, [=](SettingsData& s) { s.flags = on ? (s.flags | flag) : (s.flags & ~flag); });
}

void SetFullScreen(bool full)
{
    const SettingsData& cur = Cur();
    if (((cur.flags & F_FULLSCREEN) != 0) == full) return;
    ScreenSize size = { cur.width, cur.height };
    std::wstring what = full ? L"画面模式 = 全屏" : L"画面模式 = 窗口";
    const std::vector<ScreenSize>& modes = w->sizes[1];
    if (full && !Listed(modes, size)) {
        // Full screen takes only a mode the display has.
        size = NearestSize(modes, size);
        what += L"，分辨率改成显示器支持的 " + ScreenSizeText(size);
    }
    Change(what, false, [=](SettingsData& s) {
        s.flags = full ? (s.flags | F_FULLSCREEN) : (s.flags & ~(uint32_t)F_FULLSCREEN);
        s.width = size.w;
        s.height = size.h;
    });
}

// Opens the list of sizes below the box that shows the size.
void PickSize()
{
    const std::vector<ScreenSize>& list = w->sizes[(Cur().flags & F_FULLSCREEN) ? 1 : 0];
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < list.size(); i++) {
        const bool now = list[i].w == Cur().width && list[i].h == Cur().height;
        AppendMenuW(menu, MF_STRING | (now ? MF_CHECKED : 0), i + 1, ScreenSizeText(list[i]).c_str());
    }
    POINT at = { MulDiv((int)w->sizeBox.x, w->dpi, 96), MulDiv((int)(w->sizeBox.y + w->sizeBox.h + 2), w->dpi, 96) };
    ClientToScreen(w->hwnd, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, w->hwnd, nullptr);
    DestroyMenu(menu);
    if (picked < 1 || (size_t)picked > list.size()) return;
    const ScreenSize size = list[(size_t)picked - 1];
    Change(L"分辨率 = " + ScreenSizeText(size), false, [=](SettingsData& s) {
        s.width = size.w;
        s.height = size.h;
    });
}

void ResetButtons()
{
    // One click on it would throw 24 chosen keys away: it takes a second one.
    const ULONGLONG now = GetTickCount64();
    if (!w->resetAsked || now - w->resetAsked > 5000) {
        w->resetAsked = now;
        Say(L"要把这 24 个按键都恢复成默认吗？再点一次「恢复默认」确认。", true);
        return;
    }
    w->resetAsked = 0;
    if (!w->pad) {
        Change(L"键盘按键恢复默认", true, [](SettingsData& s) { memcpy(s.hid[0].rule, DefaultKeyRules(), sizeof s.hid[0].rule); });
        return;
    }
    const PadDevice* pad = Pad();
    if (!pad || !PadSlot()) return;
    const GUID instance = pad->instance;
    const std::wstring name = pad->name;
    Change(L"手柄按键恢复默认", true, [=](SettingsData& s) {
        for (int n = 1; n <= 8; n++)
            if (GuidEq(s.hid[n].guid, instance)) DefaultPadRules(name, s.hid[n].rule);
    });
}

void Activate(int id)
{
    if (id != O_RESET) w->resetAsked = 0;
    if (id >= O_TAB && id < O_TAB + PageCount) {
        w->page = id - O_TAB;
        if (!w->warn) w->note.clear();
        return;
    }
    if (id >= O_CELL && id < O_CELL + 24) {
        // A click on the slot that is waiting calls the wait off.
        if (w->waiting == id - O_CELL) {
            StopWaiting();
            Say(L"");
        } else {
            StartWaiting(id - O_CELL);
        }
        return;
    }
    if (id >= O_BUFFER && id < O_BUFFER + 8) {
        const uint32_t level = (uint32_t)(id - O_BUFFER);
        if (Cur().soundBuffer != level) Change(Fmt(L"音频缓冲 = %u", level + 1), false, [=](SettingsData& s) { s.soundBuffer = level; });
        return;
    }
    if (id >= O_VSYNC && id < O_VSYNC + 3) {
        static const uint32_t kBits[3] = { F_VSYNC_OFF, F_VSYNC_ON1, F_VSYNC_ON2 };
        static const wchar_t* const kNames[3] = { L"关闭", L"启用 1", L"启用 2" };
        const uint32_t all = F_VSYNC_OFF | F_VSYNC_ON1 | F_VSYNC_ON2, bit = kBits[id - O_VSYNC];
        if ((Cur().flags & all) != bit)
            Change(Fmt(L"垂直同步 = %s", kNames[id - O_VSYNC]), false, [=](SettingsData& s) { s.flags = (s.flags & ~all) | bit; });
        return;
    }
    switch (id) {
    case O_CLOSE: w->done = true; break;
    case O_RESET: ResetButtons(); break;
    case O_FULL: SetFullScreen(false); break;
    case O_FULL + 1: SetFullScreen(true); break;
    case O_SIZE: PickSize(); break;
    case O_FPS_GAME:
    case O_FPS_GAME + 1:
        if (((Cur().flags & F_60FPS_GAME) != 0) != (id == O_FPS_GAME))
            Change(id == O_FPS_GAME ? L"帧率（游戏中）= 60" : L"帧率（游戏中）= 30", false, [=](SettingsData& s) {
                s.flags = id == O_FPS_GAME ? (s.flags | F_60FPS_GAME) : (s.flags & ~(uint32_t)F_60FPS_GAME);
            });
        break;
    case O_FPS_REPLAY:
    case O_FPS_REPLAY + 1:
        if (((Cur().flags & F_60FPS_REPLAY) != 0) != (id == O_FPS_REPLAY))
            Change(id == O_FPS_REPLAY ? L"帧率（回放和演示）= 60" : L"帧率（回放和演示）= 30", false, [=](SettingsData& s) {
                s.flags = id == O_FPS_REPLAY ? (s.flags | F_60FPS_REPLAY) : (s.flags & ~(uint32_t)F_60FPS_REPLAY);
            });
        break;
    case O_HDR: SetFlag(L"HDR", F_HDR, !(Cur().flags & F_HDR)); break;
    case O_P2P: SetFlag(L"P2P 自动", F_P2P_AUTO, !(Cur().flags & F_P2P_AUTO)); break;
    case O_UDP_AUTO: SetFlag(L"UDP 端口自动", F_UDP_AUTO, !(Cur().flags & F_UDP_AUTO)); break;
    case O_VOICE: SetFlag(L"语音聊天", F_VOICE, !(Cur().flags & F_VOICE)); break;
    case O_PORT:
    case O_PORT + 1:
        if (w->port != id - O_PORT) BeginPort(id - O_PORT);
        break;
    case O_SOUND: {
        // The sound devices of Windows, where the official program sends people too.
        const bool opened = (INT_PTR)ShellExecuteW(w->hwnd, L"open", L"control.exe", L"mmsys.cpl", nullptr, SW_SHOWNORMAL) > 32;
        Log(L"设置窗口: 打开 Windows 的声音设置（%s）", opened ? L"已打开" : L"没有打开");
        if (!opened) Say(L"Windows 的声音设置没有打开。", true);
        break;
    }
    }
}

// ---------------------------------------------------------------- drawing

void DrawCard(Canvas& c, float y, float h)
{
    c.Fill(kCardX, y, kCardW, h, 10, c.t.card);
    c.Stroke(kCardX, y, kCardW, h, 10, c.t.line);
}

void DrawButton(Canvas& c, const Rc& r, int id, const std::wstring& text, bool enabled = true)
{
    const Theme& t = c.t;
    const bool hot = enabled && w->hover == id, down = hot && w->pressed == id;
    c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(r.x, r.y, r.w, r.h, 8, t.line);
    c.Text(text, r.x, r.y, r.w, r.h, enabled ? t.text : t.mute, Canvas::Center);
    if (enabled) w->hits.push_back({ r, id });
}

// One choice of several, like the vibration choice of the main window. It ends at `right` and grows to the left.
// chosen: 0-based, -1 when none of them is.
void DrawChoice(Canvas& c, float right, float y, int idBase, const wchar_t* const* names, int count, float each, int chosen)
{
    const Theme& t = c.t;
    const Rc box = { right - (count * (each + 2) + 2), y, count * (each + 2) + 2, 30 };
    c.Fill(box.x, box.y, box.w, box.h, 8, t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
    for (int i = 0; i < count; i++) {
        const Rc r = { box.x + 2 + i * (each + 2), box.y + 2, each, box.h - 4 };
        const int id = idBase + i;
        const bool on = chosen == i, hot = w->hover == id, down = hot && w->pressed == id;
        if (on) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.primaryDown : t.primary);
        else if (hot) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.btnDown : t.btnHover);
        c.Text(names[i], r.x, r.y, r.w, r.h, on ? t.onPrimary : t.text, Canvas::Center, on);
        w->hits.push_back({ r, id });
    }
}

// A switch at the right end of a form row.
void DrawSwitch(Canvas& c, float rowY, int id, bool on)
{
    const Rc r = { kRight - 36, rowY + 12, 36, 20 };
    c.Toggle(r.x, r.y, on);
    w->hits.push_back({ { r.x - 8, r.y - 8, r.w + 16, r.h + 16 }, id });
}

// The left half of a form row: what the row is about and, under it, a remark in small print. Returns the row's top.
float DrawRow(Canvas& c, float top, int row, const std::wstring& label, const std::wstring& remark = L"")
{
    const float y = top + row * kRow;
    if (row > 0) c.Fill(kCardX + 1, y, kCardW - 2, 96.0f / w->dpi, 0, c.t.line);     // one pixel
    if (remark.empty()) {
        c.Text(label, kLeft, y, 200, kRow, c.t.text);
    } else {
        c.Text(label, kLeft, y + 5, 200, 19, c.t.text);
        c.Text(remark, kLeft, y + 23, 230, 16, c.t.mute, Canvas::Left, false, 8);
    }
    return y;
}

// The 24 button slots in two columns, each with what it is set to. rules: null when there is nothing to show.
void DrawGrid(Canvas& c, float top, const HidRule* rules, const bool* hasAxis)
{
    const Theme& t = c.t;
    DrawCard(c, top, kGridH);
    for (int i = 0; i < 24; i++) {
        const int slot = kSlotOrder[i], id = O_CELL + slot;
        const float x = kLeft + (i / 12) * 224, y = top + 7 + (i % 12) * kCell;
        // What the slot is set to is held right now: the cell is filled, which a cell that waits is not.
        const bool lit = rules && w->waiting != slot && SlotLit(slot);
        c.Text(Slot(slot), x, y, 62, kCell, lit ? t.liveText : t.sub, Canvas::Left, lit, 8.5f);
        const Rc cell = { x + 64, y + 2, 140, kCell - 4 };
        const bool hot = rules && w->hover == id, down = hot && w->pressed == id;
        if (w->waiting == slot) {
            c.Fill(cell.x, cell.y, cell.w, cell.h, 6, t.liveBg);
            c.Stroke(cell.x, cell.y, cell.w, cell.h, 6, t.live);
            c.Text(w->pad ? L"请按手柄…" : L"请按键…", cell.x, cell.y, cell.w, cell.h, t.liveText, Canvas::Center, false, 8.5f);
        } else if (lit) {
            c.Fill(cell.x, cell.y, cell.w, cell.h, 6, t.live);
            c.Text(RuleText(rules[slot], hasAxis), cell.x + 4, cell.y, cell.w - 8, cell.h, t.onLive, Canvas::Center, true, 8.5f);
        } else {
            c.Fill(cell.x, cell.y, cell.w, cell.h, 6, down ? t.btnDown : hot ? t.btnHover : t.btn);
            c.Stroke(cell.x, cell.y, cell.w, cell.h, 6, t.line);
            if (rules)
                c.Text(RuleText(rules[slot], hasAxis), cell.x + 4, cell.y, cell.w - 8, cell.h, rules[slot].type >= 0x11 ? t.mute : t.text,
                    Canvas::Center, false, 8.5f);
        }
        if (rules) w->hits.push_back({ cell, id });
    }
}

void DrawDisplay(Canvas& c)
{
    static const wchar_t* const kMode[] = { L"窗口", L"全屏" };
    static const wchar_t* const kFps[] = { L"60", L"30" };
    static const wchar_t* const kVsync[] = { L"关闭", L"启用 1", L"启用 2" };
    const SettingsData& cur = Cur();
    DrawCard(c, kPageTop, 6 * kRow);
    float y = DrawRow(c, kPageTop, 0, L"画面模式");
    DrawChoice(c, kRight, y + 7, O_FULL, kMode, 2, 64, (cur.flags & F_FULLSCREEN) ? 1 : 0);

    y = DrawRow(c, kPageTop, 1, L"分辨率");
    const Rc box = { kRight - 200, y + 7, 200, 30 };
    const bool hot = w->hover == O_SIZE, down = hot && w->pressed == O_SIZE;
    c.Fill(box.x, box.y, box.w, box.h, 8, down ? c.t.btnDown : hot ? c.t.btnHover : c.t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, c.t.line);
    c.Text(ScreenSizeText({ cur.width, cur.height }), box.x + 10, box.y, box.w - 36, box.h, c.t.text);
    c.Chevron(box.x + box.w - 17, box.y + box.h / 2, false, c.t.glyph);
    w->hits.push_back({ box, O_SIZE });
    w->sizeBox = box;

    y = DrawRow(c, kPageTop, 2, L"帧率 · 游戏中");
    DrawChoice(c, kRight, y + 7, O_FPS_GAME, kFps, 2, 64, (cur.flags & F_60FPS_GAME) ? 0 : 1);
    y = DrawRow(c, kPageTop, 3, L"帧率 · 回放和演示");
    DrawChoice(c, kRight, y + 7, O_FPS_REPLAY, kFps, 2, 64, (cur.flags & F_60FPS_REPLAY) ? 0 : 1);
    y = DrawRow(c, kPageTop, 4, L"垂直同步");
    DrawChoice(c, kRight, y + 7, O_VSYNC, kVsync, 3, 60, (cur.flags & F_VSYNC_OFF) ? 0 : (cur.flags & F_VSYNC_ON1) ? 1 : (cur.flags & F_VSYNC_ON2) ? 2 : -1);

    // HDR is on offer when a display runs in HDR - and when the file has it on, so that it can be turned off.
    const bool on = (cur.flags & F_HDR) != 0;
    y = DrawRow(c, kPageTop, 5, L"HDR", w->hdr ? L"" : L"没有检测到开着 HDR 的显示器");
    if (w->hdr || on) DrawSwitch(c, y, O_HDR, on);
    else c.Text(L"不可用", kRight - 120, y, 120, kRow, c.t.mute, Canvas::Right);
}

void DrawKeyboard(Canvas& c)
{
    c.Text(L"键盘按键", 14, kPageTop, 240, 30, c.t.text, Canvas::Left, true);
    DrawButton(c, { kW - 12 - 88, kPageTop, 88, 30 }, O_RESET, L"恢复默认");
    DrawGrid(c, kPageTop + 38, Cur().hid[0].rule, nullptr);
}

void DrawAudio(Canvas& c)
{
    static const wchar_t* const kLevels[] = { L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8" };
    const SettingsData& cur = Cur();
    DrawCard(c, kPageTop, 2 * kRow);
    float y = DrawRow(c, kPageTop, 0, L"音频缓冲", L"游戏里声音断断续续时调大");
    DrawChoice(c, kRight, y + 7, O_BUFFER, kLevels, 8, 26, cur.soundBuffer < 8 ? (int)cur.soundBuffer : -1);
    y = DrawRow(c, kPageTop, 1, L"系统的声音设置");
    DrawButton(c, { kRight - 180, y + 7, 180, 30 }, O_SOUND, L"打开 Windows 声音设置");
}

void DrawOnline(Canvas& c)
{
    const Theme& t = c.t;
    const SettingsData& cur = Cur();
    const bool automatic = (cur.flags & F_UDP_AUTO) != 0;
    DrawCard(c, kPageTop, 4 * kRow);
    float y = DrawRow(c, kPageTop, 0, L"P2P 自动");
    DrawSwitch(c, y, O_P2P, (cur.flags & F_P2P_AUTO) != 0);
    y = DrawRow(c, kPageTop, 1, L"UDP 端口自动", L"游戏默认用 5739 和 5740");
    DrawSwitch(c, y, O_UDP_AUTO, automatic);
    y = DrawRow(c, kPageTop, 2, L"UDP 端口", automatic ? L"关掉「UDP 端口自动」后可以改" : L"1025 ~ 65535，两个要不同");
    for (int i = 0; i < 2; i++) {
        const Rc r = { kRight - 164 + i * 86, y + 8, 78, 28 };
        const bool typing = w->port == i;
        const std::wstring text = typing ? w->portText : Fmt(L"%u", cur.udpPort[i]);
        c.Fill(r.x, r.y, r.w, r.h, 6, automatic ? t.card : t.btn);
        c.Stroke(r.x, r.y, r.w, r.h, 6, typing ? t.primary : t.line);
        if (typing && w->portFresh) c.Fill(r.x + 7, r.y + 5, c.TextWidth(text) + 7, r.h - 10, 3, t.sel);
        c.Text(text, r.x + 8, r.y, r.w - 12, r.h, automatic ? t.mute : t.text);
        if (typing && !w->portFresh && w->caretOn) c.Fill(r.x + 11 + c.TextWidth(text), r.y + 6, 96.0f / w->dpi, r.h - 12, 0, t.text);
        if (!automatic) w->hits.push_back({ r, O_PORT + i });
    }
    y = DrawRow(c, kPageTop, 3, L"语音聊天");
    DrawSwitch(c, y, O_VOICE, (cur.flags & F_VOICE) != 0);
}

void DrawPad(Canvas& c)
{
    const PadDevice* pad = Pad();
    const int n = PadSlot();
    const std::wstring title = n ? Fmt(L"控制器 %d · %s", n, w->padName.c_str()) : w->padName + (pad ? L"（现在没有入座）" : L"（已断开）");
    c.Text(title, 14, 12, kW - 14 - 12 - 88 - 10, 30, n ? c.t.text : c.t.mute, Canvas::Left, true);
    DrawButton(c, { kW - 12 - 88, 12, 88, 30 }, O_RESET, L"恢复默认", n != 0);
    DrawGrid(c, 50, n ? Cur().hid[n].rule : nullptr, pad ? pad->hasAxis : nullptr);
}

void Paint(HDC dc)
{
    Canvas c(dc, w->dpi, ThemeFor(w->host->dark), w->host->fontFamily);
    const Theme& t = c.t;
    const float height = w->pad ? kPadH : kSettingsH;
    w->hits.clear();
    c.Fill(0, 0, kW, height, 0, t.win);

    bool buttons = w->pad;      // the page is about a button table
    if (w->pad) {
        DrawPad(c);
    } else {
        static const wchar_t* const kTabs[PageCount] = { L"显示", L"键盘", L"音频", L"在线" };
        for (int i = 0; i < PageCount; i++) {
            const Rc r = { 12 + i * 68.0f, 10, 64, 30 };
            const int id = O_TAB + i;
            const bool on = w->page == i;
            if (on) c.Fill(r.x, r.y, r.w, r.h, 8, t.sel);
            else if (w->hover == id) c.Fill(r.x, r.y, r.w, r.h, 8, t.hover);
            c.Text(kTabs[i], r.x, r.y, r.w, r.h, on ? t.text : t.sub, Canvas::Center, on);
            w->hits.push_back({ r, id });
        }
        switch (w->page) {
        case PageDisplay: DrawDisplay(c); break;
        case PageKeyboard: DrawKeyboard(c); break;
        case PageAudio: DrawAudio(c); break;
        case PageOnline: DrawOnline(c); break;
        }
        buttons = w->page == PageKeyboard;
    }

    // one line about what just happened; on a page of buttons, what is held, or else what to do there
    std::wstring note = w->note;
    bool warn = w->warn && !w->note.empty();
    if (buttons && w->waiting < 0) {        // the question of a cell that waits stays where it is
        bool heldWarn = false;
        const std::wstring held = HeldNote(heldWarn);
        if (!held.empty()) {
            note = held;
            warn = heldWarn;
        }
    }
    if (note.empty() && buttons) note = w->pad ? L"点一格，再按手柄上想用的键。" : L"点一格，再按键盘上想用的键。";
    c.Text(note, 14, height - 70, kW - 28, 20, warn ? t.warn : t.sub);

    // where a change goes from here
    const wchar_t* hint = L"改动立刻保存，重启游戏后生效。";
    if (!w->host->gameFile) hint = L"改动立刻保存到这个设置文件。";
    else if (buttons) hint = w->host->applyOnClose ? L"改动立刻保存；关闭这个窗口时应用到游戏，不用重启。" : L"改动立刻保存；点主窗口的「应用」对游戏生效，不用重启。";
    c.Text(hint, 14, height - 44, kW - 14 - 12 - 84 - 12, 32, t.mute, Canvas::Left, false, 8.5f);
    DrawButton(c, { kW - 12 - 84, height - 44, 84, 32 }, O_CLOSE, L"关闭");
}

// Draws into a memory bitmap and copies it over in one go, so nothing flickers.
void PaintWindow(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bitmap);
    Paint(mem);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

// ---------------------------------------------------------------- pointing and typing

int HitTest(float x, float y)
{
    for (size_t i = w->hits.size(); i-- > 0;)
        if (w->hits[i].r.Has(x, y)) return w->hits[i].id;
    return O_NONE;
}

void OnPointer(HWND hwnd, UINT msg, LPARAM lp)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / w->dpi, y = GET_Y_LPARAM(lp) * 96.0f / w->dpi;
    const int before = w->hover, beforePressed = w->pressed;
    int clicked = O_NONE;
    switch (msg) {
    case WM_MOUSEMOVE:
        w->hover = HitTest(x, y);
        if (!w->tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            w->tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        w->hover = O_NONE;
        w->tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        w->hover = w->pressed = HitTest(x, y);
        // A press elsewhere ends what was being typed or waited for.
        if (w->port >= 0 && w->pressed != O_PORT + w->port) EndPort(true);
        if (w->waiting >= 0 && w->pressed != O_CELL + w->waiting) {
            StopWaiting();
            Say(L"");
        }
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
        w->hover = HitTest(x, y);
        if (w->pressed && w->hover == w->pressed) clicked = w->pressed;
        w->pressed = O_NONE;
        if (GetCapture() == hwnd) ReleaseCapture();
        break;
    }
    if (clicked) Activate(clicked);
    if (clicked || w->hover != before || w->pressed != beforePressed) {
        InvalidateRect(hwnd, nullptr, FALSE);
        // At once: the list of what is where has to fit what the next click sees.
        if (clicked) UpdateWindow(hwnd);
    }
}

// True when the key was used up here.
bool OnKeyDown(WPARAM key, LPARAM info)
{
    if (w->waiting >= 0) {
        if (key == VK_ESCAPE) {
            StopWaiting();
            Say(L"");
        } else if (!w->pad && !(info & (1L << 30))) {       // not the repeats of a key that is held
            TakeKey(key, info);
        }
        return true;
    }
    if (w->port >= 0) {
        if (key == VK_RETURN) {
            EndPort(true);
        } else if (key == VK_ESCAPE) {
            EndPort(false);
        } else if (key == VK_TAB) {
            const int other = 1 - w->port;
            EndPort(true);
            BeginPort(other);
        } else if (key == VK_BACK) {
            if (w->portFresh) w->portText.clear();
            else if (!w->portText.empty()) w->portText.pop_back();
            w->portFresh = false;
            Redraw();
        }
        return true;
    }
    if (key == VK_ESCAPE) {
        w->done = true;
        return true;
    }
    return false;
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_CREATE:
        w->hwnd = hwnd;
        w->dpi = (int)GetDpiForWindow(hwnd);
        ApplyTitleBar(hwnd, ThemeFor(w->host->dark));
        // Keys are taken as they are pressed: no input method in between.
        ImmAssociateContext(hwnd, nullptr);
        if (w->pad) {
            SetTimer(hwnd, T_STATE, 400, nullptr);
            SetTimer(hwnd, T_HELD, 40, nullptr);
        }
        return 0;
    case WM_DPICHANGED: {
        w->dpi = HIWORD(wp);
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Redraw();
        return 0;
    }
    case WM_DISPLAYCHANGE:
        w->sizes[0] = ScreenSizes(false);
        w->sizes[1] = ScreenSizes(true);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintWindow(hwnd);
        return 0;
    case WM_TIMER:
        if (wp == T_WATCH && w->waiting >= 0 && w->pad) {
            WatchPad();
        } else if (wp == T_HELD) {
            WatchHeld();
        } else if (wp == T_CARET) {
            w->caretOn = !w->caretOn;
            Redraw();
        } else if (wp == T_STATE) {
            // The pad may leave, come back, or be given another controller while the window is open.
            const int slot = PadSlot();
            if (slot != w->seenSlot) {
                if (slot && !w->seenSlot) Say(L"手柄连上了，可以继续设置。");
                else if (!slot && w->waiting < 0) Say(Pad() ? L"这只手柄现在没有入座。" : L"手柄断开了。", true);
                Redraw();
            }
            w->seenSlot = slot;
        }
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        OnPointer(hwnd, msg, lp);
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (!w->pad) TrackKey(wp, lp, true);
        if (OnKeyDown(wp, lp)) return 0;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (!w->pad) TrackKey(wp, lp, false);
        break;
    case WM_KILLFOCUS:
        // The keys that are let go while another window is in front are not heard of here.
        memset(w->keyDown, 0, sizeof w->keyDown);
        Redraw();
        break;
    case WM_CHAR:
        if (w->port >= 0 && wp >= L'0' && wp <= L'9') {
            if (w->portFresh) w->portText.clear();
            w->portFresh = false;
            if (w->portText.size() < 5) w->portText += (wchar_t)wp;
            w->caretOn = true;
            Redraw();
        }
        return 0;
    case WM_SYSCOMMAND:
        // Alt and F10 are keys like the others here, not the way into a menu the window does not have.
        if ((wp & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    case WM_CLOSE:
        w->done = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Shows the window over the main one and stays until it is closed.
OptionsResult Run(const OptionsHost& host, bool pad, const std::wstring& padPath, const std::wstring& padName)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof wc;
        wc.style = CS_DBLCLKS;
        wc.hInstance = host.inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(host.inst, MAKEINTRESOURCEW(1));
        wc.lpfnWndProc = Proc;
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    if (w || !host.owner || !host.input || !host.current || !host.edit) return OptionsResult();

    Win win;
    win.host = &host;
    win.pad = pad;
    win.padPath = padPath;
    win.padName = padName;
    if (!pad) {
        win.hdr = HdrDisplayPresent();
        win.sizes[0] = ScreenSizes(false);
        win.sizes[1] = ScreenSizes(true);
    }
    w = &win;
    if (const PadDevice* d = pad ? Pad() : nullptr) win.padPort = d->port;
    win.seenSlot = pad ? PadSlot() : -1;
    Log(L"设置窗口: 打开「%s」%s", pad ? L"手柄按键" : L"游戏设置", pad ? padName.c_str() : win.hdr ? L"（有开着 HDR 的显示器）" : L"");

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU, exStyle = WS_EX_DLGMODALFRAME;
    const int dpi = (int)GetDpiForWindow(host.owner);
    RECT rc = { 0, 0, MulDiv((int)kW, dpi, 96), MulDiv((int)(pad ? kPadH : kSettingsH), dpi, 96) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
    const int width = rc.right - rc.left, height = rc.bottom - rc.top;
    // Over the middle of the main window, as far as the screen has room there.
    RECT owner;
    GetWindowRect(host.owner, &owner);
    int x = owner.left + (owner.right - owner.left - width) / 2, y = owner.top + (owner.bottom - owner.top - height) / 2;
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof monitor;
    if (GetMonitorInfoW(MonitorFromWindow(host.owner, MONITOR_DEFAULTTONEAREST), &monitor)) {
        x = std::max((int)monitor.rcWork.left, std::min(x, (int)monitor.rcWork.right - width));
        y = std::max((int)monitor.rcWork.top, std::min(y, (int)monitor.rcWork.bottom - height));
    }
    HWND hwnd = CreateWindowExW(exStyle, kClass, pad ? L"手柄按键" : L"游戏设置", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (!hwnd) {
        w = nullptr;
        return OptionsResult();
    }
    EnableWindow(host.owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    SetFocus(hwnd);

    MSG msg;
    while (!win.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // What was still being typed is taken as it stands; a wait for a key just ends.
    EndPort(true);
    StopWaiting();
    EnableWindow(host.owner, TRUE);
    DestroyWindow(hwnd);
    w = nullptr;
    SetForegroundWindow(host.owner);
    Log(L"设置窗口: 关闭（%s）", win.result.buttons ? L"改了按键" : win.result.changed ? L"改了设置" : L"没有改动");
    return win.result;
}

} // namespace

OptionsResult RunGameSettings(const OptionsHost& host)
{
    return Run(host, false, L"", L"");
}

OptionsResult RunPadButtons(const OptionsHost& host, const std::wstring& padPath, const std::wstring& padName)
{
    return Run(host, true, padPath, padName);
}
