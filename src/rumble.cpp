#include "rumble.h"
#include "live.h"
#include "log.h"
#include <cfgmgr32.h>
#include <cwctype>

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

const DWORD kPollMs = 4;            // how often the game's values are looked at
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
    PadMotors motors;               // what it was last told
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
    s = Seat();
}

} // namespace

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
    thread_ = CreateThread(nullptr, 0, Entry, this, 0, nullptr);
    if (!thread_ && stop_) {
        CloseHandle(stop_);
        stop_ = nullptr;
    }
}

void RumbleBridge::Set(Mode mode, int triggerPercent)
{
    InterlockedExchange(&mode_, mode);
    InterlockedExchange(&triggerPercent_, triggerPercent < 0 ? 0 : triggerPercent > 100 ? 100 : triggerPercent);
}

void RumbleBridge::Stop()
{
    if (!thread_) return;
    SetEvent(stop_);
    WaitForSingleObject(thread_, 3000);
    CloseHandle(thread_);
    CloseHandle(stop_);
    thread_ = stop_ = nullptr;
    AcquireSRWLockExclusive(&lock_);
    status_ = Status();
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
    bool watching = false, saidOff = false;
    int logged = 0, saidMode = -1, saidPercent = -1;

    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const Mode mode = (Mode)mode_;
        const int percent = (int)triggerPercent_;
        if ((int)mode != saidMode || (mode == Strong && percent != saidPercent)) {
            saidMode = mode;
            saidPercent = percent;
            if (mode == Strong) Log(L"震动: 加强模式，Xbox One 类手柄的两个扳机马达 = 左马达的 %d%%", percent);
            else Log(L"震动: 原版模式");
        }

        if (!watching || now - lastRefresh >= kRefreshMs) {
            // Who sits where, as the game itself has it.
            lastRefresh = now;
            SettingsData mem;
            std::vector<LiveGame::GameDevice> devices;
            const bool ready = game.Open() == LiveGame::Ready && game.ReadSettings(mem) && !(mem.flags & F_XINPUT) && game.ReadDevices(devices);
            if (ready != watching) Log(L"震动: %s", ready ? L"开始读取游戏（DirectInput 模式）" : L"停止读取游戏");
            watching = ready;
            st.bound = st.pads = 0;
            for (int c = 0; c < 8; c++) {
                std::wstring path;
                if (watching)
                    for (const LiveGame::GameDevice& d : devices)
                        if (d.slot == c && d.connected) path = d.path;
                if (_wcsicmp(path.c_str(), seat[c].hidPath.c_str()) != 0) {
                    Release(seat[c]);
                    seat[c].hidPath = path;
                    if (!path.empty()) {
                        seat[c].interfacePath = XusbInterfaceOf(path);
                        seat[c].handle = XusbOpen(seat[c].interfacePath);
                        if (seat[c].handle != INVALID_HANDLE_VALUE) {
                            // Whether the pad takes the four-motor command is tried out with one that stops
                            // all motors: nothing is running on a pad that has just been found.
                            seat[c].motors.fourMotors = XusbHasTriggerMotors(seat[c].interfacePath) && XusbVibrate4(seat[c].handle, 0, 0, 0, 0);
                            Log(L"震动: 控制器 %d 的手柄可以震动%s，驱动接口 %s", c + 1, seat[c].motors.fourMotors ? L"，带扳机马达" : L"",
                                seat[c].interfacePath.c_str());
                        } else if (seat[c].interfacePath.empty()) {
                            Log(L"震动: 控制器 %d 的手柄没有 Xbox 类的驱动接口，不能震动（%s）", c + 1, path.c_str());
                        } else {
                            Log(L"震动: 控制器 %d 的驱动接口打不开（错误 %lu）: %s", c + 1, GetLastError(), seat[c].interfacePath.c_str());
                        }
                    }
                }
                if (!seat[c].hidPath.empty()) st.bound++;
                if (seat[c].handle != INVALID_HANDLE_VALUE) st.pads++;
            }
        }

        LiveGame::Vibration v;
        if (watching && !game.ReadVibration(v)) watching = false;       // the game went away: the next round finds out
        if (watching) {
            bool off = false;
            int triggerPads = 0;
            for (int c = 0; c < 8; c++) {
                Seat& s = seat[c];
                off = off || v.off[c];
                if (s.handle == INVALID_HANDLE_VALUE) continue;
                if (mode == Strong && s.motors.fourMotors) triggerPads++;
                const PadMotors::Command cmd = s.motors.Next(XusbStrength(v.off[c] ? 0.0f : v.left[c]), XusbStrength(v.off[c] ? 0.0f : v.right[c]),
                    mode == Strong, percent, now);
                if (cmd.cutNow) Log(L"震动: 控制器 %d 的震动持续超过 %llu 毫秒，已强制停止", c + 1, kStuckMs);
                if (cmd.kind == PadMotors::Command::None) continue;

                bool four = cmd.kind == PadMotors::Command::Four;
                bool ok = four ? XusbVibrate4(s.handle, cmd.left, cmd.right, cmd.trigger, cmd.trigger) : XusbVibrate(s.handle, cmd.left, cmd.right);
                if (!ok && four) {
                    // The driver does not take the command after all: the two main motors at least.
                    Log(L"震动: 控制器 %d 的四马达命令被驱动拒绝（错误 %lu），这只手柄改用两个主马达的命令", c + 1, GetLastError());
                    s.motors.GiveUpFourMotors();
                    four = false;
                    ok = XusbVibrate(s.handle, s.motors.left, s.motors.right);
                }
                if (!cmd.changed) continue;     // a repetition that keeps the vibration alive
                const bool on = s.motors.Running();
                if (on && logged < kLoggedStarts) {
                    logged++;
                    const std::wstring sentAs = four ? Fmt(L"四马达命令 左 %u%% 右 %u%% 扳机 %u%%", (unsigned)cmd.left, (unsigned)cmd.right, (unsigned)cmd.trigger)
                                                     : Fmt(L"发送 %u/%u", (unsigned)s.motors.left, (unsigned)s.motors.right);
                    Log(L"震动: 控制器 %d 左 %.2f 右 %.2f（%s%s）%s", c + 1, v.left[c], v.right[c], sentAs.c_str(), ok ? L"" : L"，驱动拒绝",
                        logged == kLoggedStarts ? L" —— 本次运行不再逐条记录" : L"");
                }
                if (!ok && !on) Log(L"震动: 控制器 %d 的停止命令被驱动拒绝（错误 %lu）", c + 1, GetLastError());
                st.commands++;
            }
            if (off != saidOff) {
                saidOff = off;
                Log(L"震动: 游戏内的「手柄振动」选项是%s的", off ? L"关" : L"开");
            }
            st.gameOff = off;
            st.triggerPads = triggerPads;
        } else {
            for (Seat& s : seat) Release(s);
            st.bound = st.pads = st.triggerPads = 0;
            st.gameOff = false;
        }
        st.watching = watching;
        AcquireSRWLockExclusive(&lock_);
        status_ = st;
        ReleaseSRWLockExclusive(&lock_);

        // Short rounds while a game is being read, long ones while waiting for one.
        DWORD wait;
        if (watching && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)kPollMs * 10000;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            HANDLE both[2] = { stop_, timer };
            wait = WaitForMultipleObjects(2, both, FALSE, 1000);
        } else {
            wait = WaitForSingleObject(stop_, watching ? kPollMs : 1000);
        }
        if (wait == WAIT_OBJECT_0) break;
    }
    for (Seat& s : seat) Release(s);
    if (timer) CloseHandle(timer);
    Log(L"震动: 转发线程结束，共发送 %llu 条命令", st.commands);
}
