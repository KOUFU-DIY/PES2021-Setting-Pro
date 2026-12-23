#include "rumble.h"
#include "ds5.h"
#include "forward.h"
#include "live.h"
#include "log.h"
#include <cfgmgr32.h>
#include <algorithm>
#include <cwctype>
#include <memory>

namespace {

// Device interface class of the Xbox controller drivers (xusb22, xinputhid, and the virtual buses that imitate them).
const GUID kXusbClass = { 0xEC87F1E3, 0xC13B, 0x4100, { 0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB } };
// "Set state": 5 bytes {device index, LED state, left motor, right motor, what to set (2 = the motors)}.
const DWORD kIoctlSetState = 0x8000A010;
// "Get state": 3 bytes {1, 1 (the version of the question), device index}. The answer is 29 bytes: its version,
// a byte that is 1 while the pad is there, a counter of reports, and from byte 11 on the pad's controls as
// XInput hands them out - buttons (2 bytes), the two triggers, the four stick axes (2 bytes each).
// Found by asking the drivers of this PC (xinputhid for Xbox One type pads, ViGEmBus for virtual Xbox 360 pads)
// while pressing one control after the other on a virtual pad; both answer in version 1.3.
const DWORD kIoctlGetState = 0x8000E00C;
// "Get battery information": 4 bytes {2, 1 (the version of the question), device index, 0 = the pad itself}. The
// answer is 4 bytes: its version, the type of the battery and how full it is, as XINPUT_BATTERY_INFORMATION has
// them. The next number in the driver's row of control codes after "get state"; taken from what is known of
// xinput1_4.dll. Asked of real pads on 2026-12-18 (xinputhid): a Series pad on a cable answers 03 01 03 03 -
// rechargeable, full - as XInput says of it; pads on Bluetooth and an Elite 2 on a cable answer 03 01 00 00,
// which is XInput's "none" for them as well.
const DWORD kIoctlGetBattery = 0x8000E018;

const DWORD kPollMs = 4;            // how often the game's values are looked at
const DWORD kIdleMs = 250;          // ... and how often when there is nothing to shake: only the lights are looked after
const ULONGLONG kSignMs = 160;      // a sign to a player: this long on, this long off
const uint8_t kSignStrength = 150;  // ... on both motors
const ULONGLONG kBatteryMs = 60000; // how often a PS5 pad whose lights show its battery is asked for it
const DWORD kRefreshMs = 500;       // how often it is checked who sits where
const ULONGLONG kStuckMs = 4000;    // the game's longest pattern step is 0.6 s: anything on for this long is cut
const ULONGLONG kResendMs = 1500;   // a four-motor command runs out after 2.55 s: a vibration that goes on is sent again in time
const ULONGLONG kGapMs = 12;        // the least time between two four-motor commands to one pad
const int kLoggedStarts = 400;      // vibrations written to the log per session

std::wstring Upper(const std::wstring& s)
{
    std::wstring out;
    for (wchar_t ch : s) out += (wchar_t)towupper(ch);
    return out;
}

// One controller's pad.
struct Seat {
    std::wstring hidPath;           // the pad the game has on this controller
    std::wstring interfacePath;     // its driver interface, empty when it has none
    HANDLE handle = INVALID_HANDLE_VALUE;
    ds5::Pad pad;                   // a PS5 pad on a cable: open, and the only thing that sends to it
    forward::Radio* radio = nullptr;    // a PS5 pad on Bluetooth: what reads it and sends to it; not this seat's to end
    PadMotors motors;               // what it was last told
    std::wstring key;               // what the pad is known by where single pads are switched off (PadKey)
    bool quiet = false;             // its vibration is switched off
    // A sign to its player that is under way: on, off, on... - how many of these are left, the one that runs
    // counted in (it is "on" while that number is odd), and when that one ends.
    int signLeft = 0;
    ULONGLONG signUntil = 0;
    // What a PS5 pad was last told to show, so that it is told again only when that changes; -1 and 0xFFFFFFFF:
    // nothing yet.
    int leds = -1;
    uint32_t colour = 0xFFFFFFFF;
    int battery = -1;               // percent, as last read for the lights; -1 = not known
    ULONGLONG batteryRead = 0;

    // A PS5 pad that takes reports right now, whichever way.
    bool Ps5() const { return pad.CanSend() || (radio && radio->Sending()); }
    bool CanShake() const { return handle != INVALID_HANDLE_VALUE || Ps5(); }
};

void Release(Seat& s)
{
    if (s.handle != INVALID_HANDLE_VALUE) {
        // What is running is stopped by the command that started it.
        if (s.motors.Running()) {
            if (s.motors.viaFour) XusbVibrate4(s.handle, 0, 0, 0, 0);
            else XusbVibrate(s.handle, 0, 0);
        }
        CloseHandle(s.handle);
    }
    if (s.pad.IsOpen()) {
        // Everything back as the pad had it: motors and triggers off, the lights its own again.
        if (s.pad.CanSend()) s.pad.Release();
        s.pad.Close();
    }
    // The same for a pad on Bluetooth; it goes on being read for the game.
    if (s.radio) s.radio->LetGo();
    s.radio = nullptr;
    s.hidPath.clear();
    s.interfacePath.clear();
    s.handle = INVALID_HANDLE_VALUE;
    s.motors = PadMotors();
    s.key.clear();
    s.quiet = false;
    s.signLeft = 0;
    s.signUntil = 0;
    s.leds = -1;
    s.colour = 0xFFFFFFFF;
    s.battery = -1;
    s.batteryRead = 0;
}

bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// A sign on a PS5 pad on Bluetooth that sits on no controller: what looks after the pad does it.
struct LooseSign {
    forward::Radio* radio;
    int left;               // as Seat::signLeft
    ULONGLONG until;        // as Seat::signUntil
    bool on;                // what the pad was last told
};

// The colours the game draws a team in on its radar when one of its nine fixed colours is chosen, by the number
// of the option (1 white, 2 "black", 3 yellow, 4 orange, 5 red, 6 pink, 7 purple, 8 blue, 9 green): the
// constants the game builds that table from (PES2021.exe 1.1.0.0, the function at RVA 0x15145C0).
const uint32_t kRadarRgb[10] = { 0, 0xFFFFFF, 0x858285, 0xFFFF59, 0xFF9C00, 0xE80069, 0xFF99CF, 0x852BF7, 0x00C2FF, 0x26B200 };

// A kit's colour for the light bar: as bright as it goes (the light is dim for dark colours), and grey for a
// black kit, which would be no light at all.
uint32_t Bright(uint8_t r, uint8_t g, uint8_t b)
{
    const int top = std::max(r, std::max(g, b));
    if (top < 40) return 0x505050;
    return (uint32_t)((r * 255 / top) << 16 | (g * 255 / top) << 8 | (b * 255 / top));
}

// Makes a PS5 pad on controller c (0-based) show what `look` says. players: who plays for which team,
// null when that is not known right now. radar: the radar colour chosen for the home and the away team, null
// when not known. Only what changed is sent.
void Show(Seat& s, int c, const RumbleBridge::Look& look, const LiveGame::Players* players, const int* radar, ULONGLONG now)
{
    // the five small lights
    uint8_t lights = 0;
    int brightness = look.ledBrightness;
    if (look.leds == Config::LedsNumber) {
        // One to five as the console shows them; six to eight look like one to three, a step dimmer.
        const int number = c + 1;
        lights = ds5::PlayerLights(number <= 5 ? number : number - 5);
        if (number > 5) brightness = std::min(2, brightness + 1);
    } else if (look.leds == Config::LedsBattery) {
        if (s.radio) {
            s.battery = s.radio->Battery();     // it has every report of the pad
        } else if (!s.batteryRead || now - s.batteryRead >= kBatteryMs) {
            ds5::State state;
            s.batteryRead = now;
            s.battery = s.pad.Read(state, 100) ? state.battery : -1;
        }
        // One light for every fifth, from the left.
        static const uint8_t kBars[6] = { 0x00, 0x01, 0x03, 0x07, 0x0F, 0x1F };
        lights = s.battery < 0 ? 0 : kBars[std::min(5, s.battery / 20 + 1)];
    }
    const int leds = lights | brightness << 8;
    if (leds != s.leds) {
        s.leds = leds;
        if (s.radio) s.radio->Leds(lights, brightness);
        else s.pad.PlayerLeds(lights, brightness);
    }

    // the light bar
    uint32_t colour = 0;
    const wchar_t* why = L"关";
    if (look.lightbar == Config::BarCursor) {
        colour = kCursorColours[c];
        why = L"光标颜色";
    } else if (look.lightbar == Config::BarOwn) {
        colour = look.lightColour;
        why = L"自选颜色";
    } else if (look.lightbar == Config::BarKit || look.lightbar == Config::BarRadar) {
        // In the middle, or nobody is choosing or playing: white, dim.
        colour = 0x303030;
        why = L"没有选边";
        const int side = players && players->seat[c].taken ? players->seat[c].side : 0;
        if (side == 1 || side == 2) {
            const LiveGame::Players::Team& team = players->team[side - 1];
            // The kit's colour only once the team is known: while sides are chosen the game holds one colour
            // for both teams that belongs to neither, and no names (seen 2026-12-15).
            const bool kit = team.hasColour && !team.name.empty();
            colour = kit ? Bright(team.r, team.g, team.b) : side == 1 ? 0xFF2020 : 0x2040FF;
            why = kit ? L"球衣色" : L"还不知道球衣，主队红、客队蓝";
            if (look.lightbar == Config::BarRadar && radar && radar[side - 1] >= 1 && radar[side - 1] <= 9) {
                colour = kRadarRgb[radar[side - 1]];
                why = L"雷达颜色";
            }
        }
    }
    if (colour != s.colour) {
        s.colour = colour;
        if (s.radio) s.radio->Lightbar(colour);
        else s.pad.Lightbar((uint8_t)(colour >> 16), (uint8_t)(colour >> 8), (uint8_t)colour);
        Log(L"灯光: 控制器 %d 的灯条 = #%06X（%s）", c + 1, colour, why);
    }
}

} // namespace

bool Ps5Path(const std::wstring& path, bool& bluetooth)
{
    std::wstring lower;
    for (wchar_t ch : path) lower += (wchar_t)towlower(ch);
    bluetooth = lower.find(L"{00001124-0000-1000-8000-00805f9b34fb}") != std::wstring::npos;
    for (const wchar_t* pid : { L"0ce6", L"0df2" }) {       // DualSense, DualSense Edge
        if (lower.find(std::wstring(L"vid_054c&pid_") + pid) != std::wstring::npos) return true;
        if (lower.find(std::wstring(L"054c_pid&") + pid) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring Ps5PadOnSeat(const std::vector<RumbleBridge::Pad>& pads, int seat)
{
    if (seat < 1 || seat > 8) return L"";
    for (const RumbleBridge::Pad& p : pads) {
        bool bluetooth = false;
        if (p.seat == seat && Ps5Path(p.path, bluetooth)) return p.path;
    }
    return L"";
}

std::wstring XusbInterfaceOf(const std::wstring& hidPath)
{
    const std::wstring id = PathToInstanceId(hidPath);
    DEVINST node = 0;
    if (id.empty() || CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return L"";
    // "VID_045E&PID_028E" of the pad, as it appears in the ids of the devices it is made of.
    std::wstring model = Upper(id);
    const size_t vid = model.find(L"VID_");
    model = vid == std::wstring::npos ? L"" : model.substr(vid, 17);

    // The interface belongs to the pad's HID device itself (Xbox One and later pads) or to a device above it:
    // an Xbox 360 pad - and the virtual pads modelled on it - is "USB\VID&PID\serial", which carries the
    // interface, then "USB\VID&PID&IG_nn", then the HID device. Only devices of the pad's own model are looked
    // at: further up come hubs and receivers, which other pads share.
    for (int level = 0; level < 3; level++) {
        wchar_t deviceId[MAX_DEVICE_ID_LEN] = L"";
        if (CM_Get_Device_IDW(node, deviceId, _countof(deviceId), 0) != CR_SUCCESS) break;
        if (level > 0 && (model.empty() || Upper(deviceId).find(model) == std::wstring::npos)) break;
        GUID cls = kXusbClass;
        ULONG length = 0;
        if (CM_Get_Device_Interface_List_SizeW(&length, &cls, deviceId, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && length > 1) {
            std::vector<wchar_t> list(length);
            if (CM_Get_Device_Interface_ListW(&cls, deviceId, list.data(), length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && list[0])
                return list.data();
        }
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
    }
    return L"";
}

HANDLE XusbOpen(const std::wstring& interfacePath)
{
    if (interfacePath.empty()) return INVALID_HANDLE_VALUE;
    return CreateFileW(interfacePath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
        nullptr);
}

bool XusbVibrate(HANDLE h, uint8_t left, uint8_t right)
{
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t command[5] = { 0, 0, left, right, 2 };
    DWORD got = 0;
    return DeviceIoControl(h, kIoctlSetState, command, sizeof command, nullptr, 0, &got, nullptr) != 0;
}

bool XusbRead(HANDLE h, XusbState& st)
{
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t ask[3] = { 1, 1, 0 }, answer[29] = {};
    DWORD got = 0;
    if (!DeviceIoControl(h, kIoctlGetState, ask, sizeof ask, answer, sizeof answer, &got, nullptr) || got != sizeof answer || answer[2] != 1)
        return false;
    st.buttons = (uint16_t)(answer[11] | (answer[12] << 8));
    st.leftTrigger = answer[13];
    st.rightTrigger = answer[14];
    memcpy(&st.leftX, answer + 15, 2);
    memcpy(&st.leftY, answer + 17, 2);
    memcpy(&st.rightX, answer + 19, 2);
    memcpy(&st.rightY, answer + 21, 2);
    return true;
}

bool XusbBattery(HANDLE h, int& type, int& level)
{
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t ask[4] = { 2, 1, 0, 0 }, answer[4] = {};
    DWORD got = 0;
    if (!DeviceIoControl(h, kIoctlGetBattery, ask, sizeof ask, answer, sizeof answer, &got, nullptr) || got != sizeof answer) return false;
    type = answer[2];
    level = answer[3];
    return level <= 3;
}

uint8_t XusbStrength(float value)
{
    // The game's XInput code: (int)(value * 65535) limited to 0..65535; XInput passes the upper byte on.
    int speed = (int)(value * 65535.0f);
    if (speed < 0) speed = 0;
    if (speed > 65535) speed = 65535;
    return (uint8_t)(speed >> 8);
}

bool XusbHasTriggerMotors(const std::wstring& interfacePath)
{
    // The driver of Xbox One type pads (xinputhid) puts the interface on the pad's HID device itself; with an
    // Xbox 360 type pad it sits on the USB device two levels above, and that driver knows two motors only.
    return _wcsnicmp(interfacePath.c_str(), L"\\\\?\\HID#", 8) == 0;
}

bool XusbVibrate4(HANDLE h, uint8_t left, uint8_t right, uint8_t leftTrigger, uint8_t rightTrigger)
{
    if (h == INVALID_HANDLE_VALUE) return false;
    auto percent = [](uint8_t v) { return (uint8_t)(v > 100 ? 100 : v); };
    // The "direct motor command" of the pad's own protocol (GIP; Microsoft's MS-GIPUSB, 3.1.5.6.1), which the
    // driver takes as a plain write of 9 bytes: which motors (all four), their strengths in percent, how long
    // (in 10 ms: 2.55 s, the longest there is), no delay, no repetition. The first byte is the report number a
    // pad on Bluetooth expects; on a cable and the wireless adapter it is not looked at.
    uint8_t command[9] = { 0x03, 0x0F, percent(leftTrigger), percent(rightTrigger), percent(left), percent(right), 0xFF, 0x00, 0x00 };
    DWORD written = 0;
    return WriteFile(h, command, sizeof command, &written, nullptr) != 0;
}

uint8_t XusbPercent(uint8_t strength)
{
    // Exactly what the pad's driver makes of the byte of the two-motor command before it goes to the pad: its
    // table of 256 values is this, rounded down (xinputhid.sys; doc/settings-protocol.md, section 7.6). So the
    // main motors get the same strength from either command.
    return (uint8_t)(strength * 100 / 255);
}

PadMotors::Command PadMotors::Next(uint8_t wantLeft, uint8_t wantRight, bool strong, int triggerPercent, ULONGLONG now)
{
    Command c;
    uint8_t l = wantLeft, r = wantRight;
    // A value that stays on far longer than any pattern lasts means the game is stuck (or this tool reads
    // something wrong): it is silenced until the game changes it.
    if (cut && l == cutLeft && r == cutRight) l = r = 0;
    else cut = false;
    if (Running() && l == left && r == right && now - since > kStuckMs) {
        cut = true;
        cutLeft = l;
        cutRight = r;
        l = r = 0;
        c.cutNow = true;
    }

    const bool four = strong && fourMotors;
    // A pad can lose a command that comes right after another one: the system's driver holds its own stop back
    // until the command before it is 10 ms old. The four-motor command does not pass that code, so it waits
    // here; and so does whatever follows a handover, which may still have a held-back stop ahead of it.
    const bool tooSoon = sentAny && now - sent < kGapMs;
    if (Running() && viaFour != four) {
        // The other command takes over (the mode was changed). What is running is stopped by the command that
        // started it - only the four-motor one reaches the triggers - and starts again a moment later.
        if (viaFour && tooSoon) return c;
        c.kind = viaFour ? Command::Four : Command::Two;
        c.changed = true;
        left = right = trigger = 0;
        sent = now;
        sentAny = handover = true;
        return c;
    }

    // The triggers follow the left motor; with the right one alone they stay still.
    const int share = triggerPercent < 0 ? 0 : triggerPercent > 100 ? 100 : triggerPercent;
    const uint8_t t = four ? (uint8_t)(XusbPercent(l) * share / 100) : 0;
    const bool changed = l != left || r != right || t != trigger;
    // The four-motor command runs out by itself: one that is still wanted is repeated before that.
    const bool again = four && (l || r) && now - sent >= kResendMs;
    if (!changed && !again) return c;
    if ((four || handover) && tooSoon) return c;    // the next round sends what is wanted then

    handover = false;
    sentAny = true;
    if (l != left || r != right) since = now;
    c.kind = four ? Command::Four : Command::Two;
    c.left = four ? XusbPercent(l) : l;
    c.right = four ? XusbPercent(r) : r;
    c.trigger = t;
    c.changed = changed;
    left = l;
    right = r;
    trigger = t;
    viaFour = four;
    sent = now;
    return c;
}

void PadMotors::GiveUpFourMotors()
{
    fourMotors = false;
    viaFour = false;
    trigger = 0;
}

void RumbleBridge::Start(Mode mode, int triggerPercent)
{
    Set(mode, triggerPercent);
    if (thread_) return;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    thread_ = stop_ && wake_ ? CreateThread(nullptr, 0, Entry, this, 0, nullptr) : nullptr;
    if (!thread_) {
        if (stop_) CloseHandle(stop_);
        if (wake_) CloseHandle(wake_);
        stop_ = wake_ = nullptr;
    }
}

void RumbleBridge::Set(Mode mode, int triggerPercent)
{
    InterlockedExchange(&mode_, mode);
    InterlockedExchange(&triggerPercent_, triggerPercent < 0 ? 0 : triggerPercent > 100 ? 100 : triggerPercent);
    if (wake_) SetEvent(wake_);
}

void RumbleBridge::SetShare(bool mates, bool rivals)
{
    InterlockedExchange(&share_, (mates ? 1 : 0) | (rivals ? 2 : 0));
    // Who plays for which team is looked at right away.
    InterlockedIncrement(&changes_);
    if (wake_) SetEvent(wake_);
}

SharedVibration ShareVibration(const float left[8], const float right[8], const bool off[8], const int side[8], bool mates, bool rivals)
{
    SharedVibration out;
    for (int c = 0; c < 8; c++) {
        out.left[c] = left[c];
        out.right[c] = right[c];
        if (off[c] || (side[c] != 1 && side[c] != 2)) continue;
        for (int d = 0; d < 8; d++) {
            if (d == c || off[d] || (side[d] != 1 && side[d] != 2)) continue;
            if (!(side[d] == side[c] ? mates : rivals)) continue;
            if (left[d] > out.left[c]) {
                out.left[c] = left[d];
                out.shared[c] = true;
            }
            if (right[d] > out.right[c]) {
                out.right[c] = right[d];
                out.shared[c] = true;
            }
        }
    }
    return out;
}

RumbleBridge::Look RumbleBridge::LookOf(const Config& cfg)
{
    Look look;
    look.lightbar = cfg.lightbar;
    look.lightColour = cfg.lightColour;
    look.leds = cfg.leds;
    look.ledBrightness = cfg.ledBrightness;
    look.radio = cfg.radio;
    return look;
}

void RumbleBridge::SetLook(const Look& look)
{
    AcquireSRWLockExclusive(&lock_);
    look_ = look;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
    if (wake_) SetEvent(wake_);
}

void RumbleBridge::SetQuiet(const std::vector<std::wstring>& keys)
{
    AcquireSRWLockExclusive(&lock_);
    quiet_ = keys;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
    if (wake_) SetEvent(wake_);
}

void RumbleBridge::SetPads(const std::vector<Pad>& pads)
{
    bool same = false;
    AcquireSRWLockExclusive(&lock_);
    same = pads.size() == pads_.size();
    for (size_t i = 0; same && i < pads.size(); i++) same = pads[i].seat == pads_[i].seat && _wcsicmp(pads[i].path.c_str(), pads_[i].path.c_str()) == 0;
    if (!same) pads_ = pads;
    ReleaseSRWLockExclusive(&lock_);
    if (same) return;
    InterlockedIncrement(&changes_);
    if (wake_) SetEvent(wake_);
}

bool RumbleBridge::Pulse(const std::wstring& hidPath, int pulses)
{
    if (!thread_ || hidPath.empty() || pulses < 1) return false;
    // A PS5 pad on Bluetooth is shaken by what looks after it here or not at all: the thread is asked in any
    // case, and does it if the pad has been taken on by then (it may have been a moment ago).
    bool bluetooth = false;
    bool taken = Ps5Path(hidPath, bluetooth) && bluetooth;
    AcquireSRWLockExclusive(&lock_);
    for (const std::wstring& held : held_)
        if (SamePath(held, hidPath)) taken = true;
    if (taken) signs_.push_back({ hidPath, pulses });
    ReleaseSRWLockExclusive(&lock_);
    if (taken) {
        InterlockedIncrement(&changes_);
        SetEvent(wake_);
    }
    return taken;
}

void RumbleBridge::Stop()
{
    if (!thread_) return;
    SetEvent(stop_);
    // Long enough for a PS5 pad on Bluetooth to be let go of, which can take seconds when it has just gone out
    // of reach (forward.h); without one the thread ends at once.
    WaitForSingleObject(thread_, 15000);
    CloseHandle(thread_);
    CloseHandle(stop_);
    CloseHandle(wake_);
    thread_ = stop_ = wake_ = nullptr;
    AcquireSRWLockExclusive(&lock_);
    status_ = Status();
    signs_.clear();
    held_.clear();
    ReleaseSRWLockExclusive(&lock_);
}

RumbleBridge::Status RumbleBridge::GetStatus()
{
    AcquireSRWLockShared(&lock_);
    Status s = status_;
    ReleaseSRWLockShared(&lock_);
    return s;
}

DWORD WINAPI RumbleBridge::Entry(void* self)
{
    ((RumbleBridge*)self)->Run();
    return 0;
}

namespace {

// Finds out what the pad that has just come onto controller c (0-based) can be told, and opens it for that.
// radio: PS5 pads on Bluetooth are read here and written into the game, so they can be told as well.
void Take(Seat& s, int c, bool radio)
{
    const std::wstring& path = s.hidPath;
    s.key = PadKey(path);
    s.interfacePath = XusbInterfaceOf(path);
    s.handle = XusbOpen(s.interfacePath);
    if (s.handle != INVALID_HANDLE_VALUE) {
        // Whether the pad takes the four-motor command is tried out with one that stops all motors: nothing is
        // running on a pad that has just been found.
        s.motors.fourMotors = XusbHasTriggerMotors(s.interfacePath) && XusbVibrate4(s.handle, 0, 0, 0, 0);
        Log(L"震动: 控制器 %d 的手柄可以震动%s，驱动接口 %s", c + 1, s.motors.fourMotors ? L"，带扳机马达" : L"", s.interfacePath.c_str());
        return;
    }
    if (!s.interfacePath.empty()) {
        Log(L"震动: 控制器 %d 的驱动接口打不开（错误 %lu）: %s", c + 1, GetLastError(), s.interfacePath.c_str());
        return;
    }
    bool bluetooth = false;
    if (!Ps5Path(path, bluetooth)) {
        Log(L"震动: 控制器 %d 的手柄不是 Xbox 类手柄，也不是 PS5 手柄，不能震动（%s）", c + 1, path.c_str());
        return;
    }
    if (bluetooth) {
        Log(radio ? L"震动: 控制器 %d 是蓝牙连接的 PS5 手柄：由本工具读它、把按键写给游戏，震动和灯光也就能发给它"
                  : L"震动: 控制器 %d 是蓝牙连接的 PS5 手柄：不震动、不亮灯（「蓝牙完整功能」关着；给它发任何东西，游戏就读不到它了）",
            c + 1);
        return;
    }
    if (!s.pad.Open(path)) {
        Log(L"震动: 控制器 %d 的 PS5 手柄打不开（错误 %lu）: %s", c + 1, s.pad.lastError, path.c_str());
        return;
    }
    if (!s.pad.CanSend()) {
        // On Bluetooth after all, though its path did not say so: it is let go untouched.
        s.pad.Close();
        Log(L"震动: 控制器 %d 的 PS5 手柄是蓝牙连接：不震动、不亮灯", c + 1);
        return;
    }
    Log(L"震动: 控制器 %d 是 PS5 手柄（%s，数据线，固件 %04X）：震动和灯光由本工具直接发给它", c + 1,
        s.pad.Kind() == ds5::DualSenseEdge ? L"DualSense Edge" : L"DualSense", s.pad.Firmware());
}

} // namespace

void RumbleBridge::Run()
{
    Log(L"震动: 转发线程启动");
    // A timer that really comes round every few milliseconds (the default tick is 15.6 ms); the plain kind on
    // systems that do not know the high-resolution one.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    LiveGame game;
    Seat seat[8];
    Status st;
    ULONGLONG lastRefresh = 0;
    bool watching = false, saidWatching = false, saidOff = false;
    int logged = 0, saidMode = -1, saidPercent = -1;
    // What the window asked for, as far as it has been taken in.
    LONG seen = -1;
    Look look;
    std::vector<std::wstring> quiet;
    std::vector<Pad> listed;            // the connected pads and where they sit in this program's table (SetPads)
    std::vector<std::wstring> held;     // what was last put into held_
    // The PS5 pads on Bluetooth that are read here and written into the game (forward.h). One is taken on when
    // the window lists it as connected or the game has it on a controller, and kept from then on - also while it
    // has no controller, and while no game runs: the pad reports in a way only this program reads until it is
    // switched off and on.
    std::vector<std::unique_ptr<forward::Radio>> radios;
    std::vector<LooseSign> loose;       // signs under way on such pads that sit on no controller

    // Whose vibration is shared with whom (share_), and the side each controller plays on in the match that is
    // running: 1 = home, 2 = away, 0 = none, or no match.
    int saidShare = 0;
    int side[8] = {};

    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const Mode mode = (Mode)mode_;
        const int percent = (int)triggerPercent_;
        const int share = (int)share_;
        if ((int)mode != saidMode || (mode == Strong && percent != saidPercent)) {
            saidMode = mode;
            saidPercent = percent;
            if (mode == Strong) Log(L"震动: 加强模式，Xbox One 类手柄的两个扳机马达 = 左马达的 %d%%，PS5 手柄用更脆的震法", percent);
            else Log(mode == Off ? L"震动: 不震动" : L"震动: 原版模式");
        }
        if (share != saidShare) {
            saidShare = share;
            Log(L"震动: 共享队友的震动 = %s，共享对手的震动 = %s", (share & 1) ? L"开" : L"关", (share & 2) ? L"开" : L"关");
        }

        std::vector<Sign> signs;
        const bool asked = changes_ != seen;
        if (asked) {
            AcquireSRWLockExclusive(&lock_);
            seen = changes_;
            look = look_;
            quiet = quiet_;
            listed = pads_;
            signs.swap(signs_);
            ReleaseSRWLockExclusive(&lock_);
        }

        // (Without a game a round is a second long, so this is every round then - but not every one of the
        // short rounds a sign makes.)
        if (asked || now - lastRefresh >= kRefreshMs) {
            // Who sits where: as the game itself has it, or without a game as this program's table has it.
            lastRefresh = now;
            SettingsData mem;
            std::vector<LiveGame::GameDevice> devices;
            const bool ready = game.Open() == LiveGame::Ready && game.ReadSettings(mem) && !(mem.flags & F_XINPUT) && game.ReadDevices(devices);
            if (ready != saidWatching) Log(L"震动: %s", ready ? L"开始读取游戏（DirectInput 模式）" : L"停止读取游戏");
            watching = saidWatching = ready;
            if (!look.radio && !radios.empty()) {
                // Switched off: the pads are given back. They are switched off for that, and come back the way
                // the game reads them.
                Log(L"震动: 「蓝牙完整功能」关掉了，交还 %d 只手柄", (int)radios.size());
                for (Seat& s : seat) s.radio = nullptr;
                loose.clear();
                for (auto& r : radios) r->Stop(true);
                radios.clear();
            }
            if (look.radio) {
                // The PS5 pads on Bluetooth that the game has on a controller, and those the window lists as
                // connected - whether they sit anywhere or not, and whether a game runs or not.
                const auto takeOn = [&](const std::wstring& path) {
                    bool bluetooth = false;
                    if (path.empty() || !Ps5Path(path, bluetooth) || !bluetooth) return;
                    for (const auto& r : radios)
                        if (SamePath(r->Path(), path)) return;
                    radios.emplace_back(new forward::Radio(path));
                };
                if (watching)
                    for (const LiveGame::GameDevice& d : devices)
                        if (d.slot >= 0 && d.connected) takeOn(d.path);
                for (const Pad& p : listed) takeOn(p.path);
            }
            st.bound = st.lit = st.radios = 0;
            for (int c = 0; c < 8; c++) {
                Seat& s = seat[c];
                std::wstring path;
                if (watching) {
                    for (const LiveGame::GameDevice& d : devices)
                        if (d.slot == c && d.connected) path = d.path;
                } else {
                    // No game says who sits where: this program's table does, for the PS5 pads.
                    path = Ps5PadOnSeat(listed, c + 1);
                }
                if (!SamePath(path, s.hidPath)) {
                    Release(s);
                    s.hidPath = path;
                    if (!path.empty()) Take(s, c, look.radio);
                }
                // What reads a pad on Bluetooth may have begun only now.
                if (!s.radio && !s.hidPath.empty())
                    for (const auto& r : radios)
                        if (SamePath(r->Path(), s.hidPath)) {
                            s.radio = r.get();
                            // It has been told nothing for this seat yet.
                            s.leds = -1;
                            s.colour = 0xFFFFFFFF;
                        }
                if (watching && !s.hidPath.empty()) st.bound++;
                if (s.Ps5()) st.lit++;
                if (s.radio && s.radio->Sending()) st.radios++;
                s.quiet = false;
                for (const std::wstring& key : quiet)
                    if (!s.key.empty() && SamePath(key, s.key)) s.quiet = true;
            }
            // Who plays for which team is only asked for when a light follows it or vibration is shared, and only
            // counts while sides are chosen or a match is on: at other times the game holds what was left over.
            LiveGame::Players players;
            const bool teams = st.lit && (look.lightbar == Config::BarKit || look.lightbar == Config::BarRadar);
            const bool havePlayers = watching && (teams || share) && game.ReadPlayers(players) && (players.choosing || players.inMatch);
            // Vibration is shared during a match, among the controllers that play in it.
            for (int c = 0; c < 8; c++) side[c] = havePlayers && players.inMatch && players.seat[c].taken ? players.seat[c].side : 0;
            // What PS5 pads show - with a game or without one (then nobody plays for a team).
            if (st.lit) {
                int radar[2] = {};
                const bool haveRadar = watching && look.lightbar == Config::BarRadar && game.ReadRadarColours(radar);
                for (int c = 0; c < 8; c++)
                    if (seat[c].Ps5()) Show(seat[c], c, look, havePlayers ? &players : nullptr, haveRadar ? radar : nullptr, now);
            }
            // The pads that can be given a sign through this thread: those on a controller, and the pads on
            // Bluetooth that are taken on but sit on none.
            std::vector<std::wstring> can;
            for (const Seat& s : seat)
                if (s.CanShake()) can.push_back(s.hidPath);
            for (const auto& r : radios) {
                bool seated = false;
                for (const Seat& s : seat) seated = seated || s.radio == r.get();
                if (!seated && r->Sending()) can.push_back(r->Path());
            }
            if (can != held) {
                held = can;
                AcquireSRWLockExclusive(&lock_);
                held_ = can;
                ReleaseSRWLockExclusive(&lock_);
            }
        }

        // The signs that were asked for begin now.
        for (const Sign& sign : signs) {
            bool begun = false;
            for (Seat& s : seat)
                if (s.CanShake() && SamePath(s.hidPath, sign.path)) {
                    s.signLeft = 2 * sign.pulses - 1;
                    s.signUntil = now + kSignMs;
                    begun = true;
                }
            // A pad on Bluetooth that sits on no controller: what looks after it shakes it.
            for (const auto& r : radios) {
                if (begun || !r->Sending() || !SamePath(r->Path(), sign.path)) continue;
                LooseSign* running = nullptr;
                for (LooseSign& l : loose)
                    if (l.radio == r.get()) running = &l;
                if (!running) {
                    loose.push_back({ r.get(), 0, 0, false });
                    running = &loose.back();
                }
                running->left = 2 * sign.pulses - 1;
                running->until = now + kSignMs;
                begun = true;
            }
        }
        // With the vibration off, and without a game, there is nothing to do round after round - unless a sign
        // is under way, or something is still running that was started before.
        const bool busy = mode != Off;
        bool signing = !loose.empty();
        for (const Seat& s : seat) signing = signing || s.signLeft > 0 || s.motors.Running();

        LiveGame::Vibration v;      // nothing, unless a game says otherwise
        if (watching && busy && !game.ReadVibration(v)) watching = false;       // the game went away: the next round finds out
        if ((watching && busy) || signing) {
            bool off = false;
            int pads = 0, triggerPads = 0;
            // What every controller gets once the vibration of its team-mates or its opponents is added to its own.
            const SharedVibration all = ShareVibration(v.left, v.right, v.off, side, (share & 1) != 0, (share & 2) != 0);
            for (int c = 0; c < 8; c++) {
                Seat& s = seat[c];
                off = off || v.off[c];
                if (!s.CanShake()) continue;
                // The game's vibration reaches this pad unless all of it is off, or this pad's is - and there is
                // none without a game.
                const bool shaken = watching && busy && !s.quiet;
                if (shaken) pads++;
                if (shaken && mode == Strong && s.motors.fourMotors) triggerPads++;
                uint8_t left = shaken && !v.off[c] ? XusbStrength(all.left[c]) : (uint8_t)0;
                uint8_t right = shaken && !v.off[c] ? XusbStrength(all.right[c]) : (uint8_t)0;
                // A sign lies over whatever the game wants.
                while (s.signLeft > 0 && now >= s.signUntil) {
                    s.signLeft--;
                    s.signUntil += kSignMs;
                }
                if (s.signLeft % 2 == 1) {
                    left = std::max(left, kSignStrength);
                    right = std::max(right, kSignStrength);
                }
                const PadMotors::Command cmd = s.motors.Next(left, right, mode == Strong, percent, now);
                if (cmd.cutNow) Log(L"震动: 控制器 %d 的震动持续超过 %llu 毫秒，已强制停止", c + 1, kStuckMs);
                if (cmd.kind == PadMotors::Command::None) continue;

                bool four = cmd.kind == PadMotors::Command::Four;
                bool ok;
                const bool ps5 = s.Ps5();
                if (s.radio && s.radio->Sending()) {
                    // On Bluetooth: the pad's own thread sends it.
                    s.radio->Vibrate(cmd.left, cmd.right, mode == Strong);
                    ok = true;
                } else if (ps5) {
                    // The harder way of shaking is the PS5 pad's "strong".
                    s.pad.crisp = mode == Strong;
                    ok = s.pad.Vibrate(cmd.left, cmd.right);
                } else {
                    ok = four ? XusbVibrate4(s.handle, cmd.left, cmd.right, cmd.trigger, cmd.trigger) : XusbVibrate(s.handle, cmd.left, cmd.right);
                    if (!ok && four) {
                        // The driver does not take the command after all: the two main motors at least.
                        Log(L"震动: 控制器 %d 的四马达命令被驱动拒绝（错误 %lu），这只手柄改用两个主马达的命令", c + 1, GetLastError());
                        s.motors.GiveUpFourMotors();
                        four = false;
                        ok = XusbVibrate(s.handle, s.motors.left, s.motors.right);
                    }
                }
                if (!cmd.changed) continue;     // a repetition that keeps the vibration alive
                const DWORD error = s.radio ? 0 : ps5 ? s.pad.lastError : GetLastError();
                const bool on = s.motors.Running();
                if (on && logged < kLoggedStarts) {
                    logged++;
                    const std::wstring sentAs = four ? Fmt(L"四马达命令 左 %u%% 右 %u%% 扳机 %u%%", (unsigned)cmd.left, (unsigned)cmd.right, (unsigned)cmd.trigger)
                                              : ps5 ? Fmt(L"PS5 手柄 %u/%u，%s", (unsigned)s.motors.left, (unsigned)s.motors.right, mode == Strong ? L"更脆的震法" : L"标准震法")
                                                    : Fmt(L"发送 %u/%u", (unsigned)s.motors.left, (unsigned)s.motors.right);
                    Log(L"震动: 控制器 %d 左 %.2f 右 %.2f（%s%s）%s%s%s", c + 1, all.left[c], all.right[c], sentAs.c_str(), ok ? L"" : L"，没有发出去",
                        all.shared[c] ? L"，别的控制器分来的" : L"", s.signLeft > 0 ? L"，给玩家的信号" : L"",
                        logged == kLoggedStarts ? L" —— 本次运行不再逐条记录" : L"");
                }
                if (!ok && !on) Log(L"震动: 控制器 %d 的停止命令没有发出去（错误 %lu）", c + 1, error);
                st.commands++;
            }
            if (watching && busy && off != saidOff) {
                saidOff = off;
                Log(L"震动: 游戏内的「手柄振动」选项是%s的", off ? L"关" : L"开");
            }
            st.gameOff = watching && busy && off;
            st.pads = pads;
            st.triggerPads = triggerPads;
        } else {
            st.pads = st.triggerPads = 0;
            st.gameOff = false;
        }
        // The signs on pads that sit on no controller: on, off, on... through what looks after the pad.
        for (size_t i = loose.size(); i-- > 0;) {
            LooseSign& l = loose[i];
            // (One that took a seat meanwhile is that seat's business from here on.)
            bool seated = false;
            for (const Seat& s : seat) seated = seated || s.radio == l.radio;
            while (l.left > 0 && now >= l.until) {
                l.left--;
                l.until += kSignMs;
            }
            const bool on = !seated && l.left % 2 == 1;
            if (on != l.on) {
                l.radio->Vibrate(on ? kSignStrength : (uint8_t)0, on ? kSignStrength : (uint8_t)0, mode == Strong);
                l.on = on;
                st.commands++;
            }
            if (seated || l.left <= 0) loose.erase(loose.begin() + i);
        }
        // (The seats of a game that is gone are given up by the next look at who sits where; what was running on
        // their pads has been stopped above.)
        if (!watching) st.bound = 0;
        st.watching = watching;
        AcquireSRWLockExclusive(&lock_);
        status_ = st;
        ReleaseSRWLockExclusive(&lock_);

        // Short rounds while there is something to shake, long ones otherwise. The window wakes the thread when
        // it asks for something.
        const bool quick = (watching && busy) || signing;
        DWORD wait;
        if (quick && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)kPollMs * 10000;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            HANDLE any[3] = { stop_, wake_, timer };
            wait = WaitForMultipleObjects(3, any, FALSE, 1000);
        } else {
            HANDLE any[2] = { stop_, wake_ };
            wait = WaitForMultipleObjects(2, any, FALSE, quick ? kPollMs : !watching ? 1000 : kIdleMs);
        }
        if (wait == WAIT_OBJECT_0) break;
    }
    // A sign that is still running on a pad without a seat ends here.
    for (const LooseSign& l : loose)
        if (l.on) l.radio->Vibrate(0, 0, false);
    loose.clear();
    for (Seat& s : seat) Release(s);
    // The pads on Bluetooth are given back: switched off, so that they come back the way the game reads them.
    for (auto& r : radios) r->Stop(true);
    radios.clear();
    if (timer) CloseHandle(timer);
    Log(L"震动: 转发线程结束，共发送 %llu 条命令", st.commands);
}
