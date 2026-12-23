#include "forward.h"
#include "devices.h"
#include "live.h"
#include "log.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <cfgmgr32.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>

namespace forward {
namespace {

// ---------------------------------------------------------------- the game's memory

struct Range {
    uint64_t base = 0, size = 0;
    bool Has(uint64_t p) const { return size && p >= base && p < base + size; }
};

// A process's memory. The handle is somebody else's (LiveGame's).
struct Mem {
    HANDLE process = nullptr;
    bool Read(uint64_t at, void* buf, size_t n) const
    {
        SIZE_T got = 0;
        return n == 0 || (ReadProcessMemory(process, (LPCVOID)(uintptr_t)at, buf, n, &got) && got == n);
    }
    bool Write(uint64_t at, const void* buf, size_t n) const
    {
        SIZE_T put = 0;
        return WriteProcessMemory(process, (LPVOID)(uintptr_t)at, buf, n, &put) && put == n;
    }
    template <class T> bool Get(uint64_t at, T& v) const { return Read(at, &v, sizeof v); }
    // The end of the block of private read/write memory an address is in - where objects live; 0 for anything
    // else. An object begins on a multiple of eight; data inside one (anyPlace) need not.
    uint64_t HeapEnd(uint64_t p, bool anyPlace = false) const
    {
        if (p < 0x10000 || p > 0x7FFFFFFFFFFFull || (!anyPlace && (p & 7))) return 0;
        MEMORY_BASIC_INFORMATION mi = {};
        if (!VirtualQueryEx(process, (LPCVOID)(uintptr_t)p, &mi, sizeof mi)) return 0;
        if (mi.State != MEM_COMMIT || mi.Type != MEM_PRIVATE) return 0;
        if (!(mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) || (mi.Protect & PAGE_GUARD)) return 0;
        return (uint64_t)(uintptr_t)mi.BaseAddress + mi.RegionSize;
    }
};

// The modules a process has loaded, in the order it loaded them. Empty when they cannot be listed (yet).
struct Module {
    std::wstring name, path;
    Range range;
};
std::vector<Module> Modules(DWORD pid)
{
    std::vector<Module> out;
    for (int tries = 0; tries < 20; tries++) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_BAD_LENGTH) break;
            Sleep(20);
            continue;
        }
        MODULEENTRY32W me = {};
        me.dwSize = sizeof me;
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
            Module m;
            m.name = me.szModule;
            m.path = me.szExePath;
            m.range.base = (uint64_t)(uintptr_t)me.modBaseAddr;
            m.range.size = me.modBaseSize;
            out.push_back(m);
        }
        CloseHandle(snap);
        break;
    }
    return out;
}

const wchar_t kDirectInput[] = L"dinput8.dll";

// DirectInput in a process: of the modules called dinput8.dll, the one that is Windows' own. A game folder can
// hold a file of that name, which the game then loads in place of Windows' and which passes everything on to it
// (a mod loader; the vibration plugin of this program's 1.x versions, which wraps none but its own virtual
// pads). The process then has two modules of the name, the folder's first, and DirectInput's objects are the
// other one's. (Found 2026-12-24: with the plugin of 1.x in the game folder the first one was taken, every pad's
// device object was "not DirectInput's", and no pad on Bluetooth was ever read.) With none in Windows' folder
// the first of the name is taken, as it was before.
// own: what was found is Windows' own. several: the process has more than one module of the name.
bool FindDirectInput(DWORD pid, Range& out, bool& own, bool& several)
{
    own = several = false;
    wchar_t folder[MAX_PATH] = L"";
    const UINT n = GetSystemDirectoryW(folder, _countof(folder));
    const std::wstring windows = n && n < _countof(folder) ? std::wstring(folder) + L"\\" + kDirectInput : std::wstring();
    int count = 0;
    for (const Module& m : Modules(pid)) {
        if (_wcsicmp(m.name.c_str(), kDirectInput)) continue;
        const bool its = !windows.empty() && !_wcsicmp(m.path.c_str(), windows.c_str());
        if (++count == 1 || (its && !own)) out = m.range;
        own = own || its;
    }
    several = count > 1;
    return count > 0;
}

// ---------------------------------------------------------------- what the game gets from DirectInput

struct JoyState {       // DIJOYSTATE
    LONG axis[6];       // X Y Z Rx Ry Rz
    LONG slider[2];
    DWORD pov[4];
    BYTE button[32];
};
static_assert(sizeof(JoyState) == sizeof(DIJOYSTATE), "DIJOYSTATE");

// A PS5 pad's raw stick or trigger value (0..255) as DirectInput hands it out with no range set (0..65535).
// DirectInput stretches the two halves separately, the middle being 128: what the game got for the raw values
// 125..130 while the pad was read both ways fits this, and so did 3551 of 3551 reports compared on 2026-12-18.
LONG AxisOf(uint8_t v)
{
    return v <= 128 ? (LONG)v * 32767 / 128 : 32768 + ((LONG)v - 129) * 32767 / 126;
}

// What the game is to see for a state of the pad: the pad's DirectInput objects as they are over Bluetooth -
// X Y the left stick, Z Rz the right one, Rx Ry the two triggers, one hat, buttons 0..13.
JoyState FromPad(const ds5::State& st)
{
    JoyState j = {};
    j.axis[0] = AxisOf(st.leftX);
    j.axis[1] = AxisOf(st.leftY);
    j.axis[2] = AxisOf(st.rightX);
    j.axis[5] = AxisOf(st.rightY);
    j.axis[3] = AxisOf(st.l2);
    j.axis[4] = AxisOf(st.r2);
    const int hat = st.buttons[0] & 15;
    j.pov[0] = hat < 8 ? (DWORD)hat * 4500 : 0xFFFFFFFF;
    j.pov[1] = j.pov[2] = j.pov[3] = 0xFFFFFFFF;
    static const struct { int byte, bit; } kButtons[14] = {
        { 0, 0x10 }, { 0, 0x20 }, { 0, 0x40 }, { 0, 0x80 },         // square cross circle triangle
        { 1, 0x01 }, { 1, 0x02 }, { 1, 0x04 }, { 1, 0x08 },         // L1 R1 L2 R2
        { 1, 0x10 }, { 1, 0x20 }, { 1, 0x40 }, { 1, 0x80 },         // create options L3 R3
        { 2, 0x01 }, { 2, 0x02 },                                   // PS, the touch pad
    };
    for (int b = 0; b < 14; b++)
        if (st.buttons[kButtons[b].byte] & kButtons[b].bit) j.button[b] = 0x80;
    return j;
}

// Everything let go: the sticks in the middle, the triggers up, no button, the cross keys in the middle (a State
// as it is made says exactly that).
JoyState AtRest()
{
    return FromPad(ds5::State());
}

bool SameJoy(const JoyState& a, const JoyState& b)
{
    return memcmp(&a, &b, sizeof a) == 0;
}

// ---------------------------------------------------------------- DirectInput's own state of a pad

// Where things are in dinput8.dll's objects (Windows 10 19045, dinput8.dll 10.0.19041; found read-only and then
// checked against what the game reads, doc/settings-protocol.md 7.13; the same in Windows 11 26300, dinput8.dll
// 10.0.26100.9949, read 2026-12-24). The device object begins with the
// interface its owner holds. At +0x60 it has a DIDATAFORMAT - the device's own format: the size of the device's
// state, how many objects (axes, buttons, hats) it has, and for each of them where it is in that state.
const uint64_t kDevCallback = 0x10;     // the object that deals with the HID device
const uint64_t kDevXlat = 0x48;         // per object 16 bytes; the first four: where it goes in the owner's data format, -1 = nowhere
const uint64_t kDevFormat = 0x60;
const uint64_t kCbState = 0x80;         // the state GetDeviceState hands out, in the device's own order
const uint64_t kCbReportIds = 0x230;    // a byte per report number: the reports DirectInput works in
const int kIdsLooked = 0x32;            // report numbers 00..31: the table is no longer than that for this pad

struct DataFormat {     // DIDATAFORMAT as it lies in a 64-bit process
    uint32_t size, objSize, flags, dataSize, count, pad;
    uint64_t objects;
};
static_assert(sizeof(DataFormat) == 0x20, "DIDATAFORMAT");

struct Chain {
    uint64_t device = 0, callback = 0, state = 0, staging = 0;
    uint32_t size = 0;
    int axisAt[8];              // where X Y Z Rx Ry Rz and two sliders are in the state; -1 = the owner does not get it
    int povAt[4];
    int buttonAt[32];
    bool idsRead = false;
    bool ids[kIdsLooked] = {};
    uint32_t loA = 0, hiA = 0, loB = 0, hiB = 0;    // the two stretches of the state that hold all of the above
    Chain()
    {
        for (int& v : axisAt) v = -1;
        for (int& v : povAt) v = -1;
        for (int& v : buttonAt) v = -1;
    }
};

// Follows a device object to DirectInput's state of the pad and works out where each control is in it. Reads
// only. False, with the reason, when anything is not as expected.
bool Resolve(const Mem& m, const Range& dinput, uint64_t device, Chain& c, std::wstring& why)
{
    c = Chain();
    c.device = device;
    uint64_t vtable = 0;
    if (!m.HeapEnd(device)) {
        why = L"设备对象不在堆上";
        return false;
    }
    if (!m.Get(device, vtable) || !dinput.Has(vtable)) {
        why = L"设备对象的虚表不在 dinput8.dll 里";
        return false;
    }
    if (!m.Get(device + kDevCallback, c.callback) || !m.HeapEnd(c.callback)) {
        why = L"设备对象 +0x10 不是指向堆上的对象";
        return false;
    }
    if (!m.Get(c.callback, vtable) || !dinput.Has(vtable)) {
        why = L"回调对象的虚表不在 dinput8.dll 里";
        return false;
    }
    uint8_t raw[0x14] = {};     // the state, the staging area, the size of both
    if (!m.Read(c.callback + kCbState, raw, sizeof raw)) {
        why = L"回调对象读不了";
        return false;
    }
    memcpy(&c.state, raw, 8);
    memcpy(&c.staging, raw + 8, 8);
    memcpy(&c.size, raw + 16, 4);
    if (c.size < 0x10 || c.size > 0x400) {
        why = Fmt(L"状态的大小不像话（0x%X）", c.size);
        return false;
    }
    if (c.state == c.staging || m.HeapEnd(c.state, true) < c.state + c.size || m.HeapEnd(c.staging, true) < c.staging + c.size) {
        why = L"状态和暂存区不是堆上的两块";
        return false;
    }

    DataFormat f = {};
    if (!m.Get(device + kDevFormat, f)) {
        why = L"设备对象的数据格式读不了";
        return false;
    }
    if (f.size != sizeof(DataFormat) || f.objSize != 0x18) {
        why = Fmt(L"设备对象 +0x60 不是数据格式（%u, %u）", f.size, f.objSize);
        return false;
    }
    if (f.dataSize != c.size) {
        why = Fmt(L"数据格式说状态有 0x%X 字节，回调对象说 0x%X", f.dataSize, c.size);
        return false;
    }
    if (f.count < 1 || f.count > 256) {
        why = Fmt(L"对象个数不像话（%u）", f.count);
        return false;
    }
    uint64_t xlat = 0;
    std::vector<uint8_t> x(f.count * 16), o(f.count * 0x18);
    if (!m.Get(device + kDevXlat, xlat) || !m.Read(xlat, x.data(), x.size()) || !m.Read(f.objects, o.data(), o.size())) {
        why = L"换算表读不了";
        return false;
    }
    uint32_t loA = 0xFFFFFFFF, hiA = 0, loB = 0xFFFFFFFF, hiB = 0;
    for (uint32_t i = 0; i < f.count; i++) {
        int32_t app = 0;
        uint32_t at = 0, type = 0;
        memcpy(&app, &x[i * 16], 4);
        memcpy(&at, &o[i * 0x18 + 8], 4);
        memcpy(&type, &o[i * 0x18 + 12], 4);
        if (app < 0) continue;      // the owner's format has no place for it
        const bool axis = (type & 0x03) != 0, button = (type & 0x0C) != 0, pov = (type & 0x10) != 0;
        if (at + (button ? 1u : 4u) > c.size) {
            why = Fmt(L"对象 %u 的位置（0x%X）超出了状态", i, at);
            return false;
        }
        if (axis && app < 32 && app % 4 == 0) {
            c.axisAt[app / 4] = (int)at;
        } else if (pov && app >= 32 && app < 48 && app % 4 == 0) {
            c.povAt[(app - 32) / 4] = (int)at;
        } else if (button && app >= 48 && app < 80) {
            c.buttonAt[app - 48] = (int)at;
        } else {
            why = Fmt(L"对象 %u 对不上：类型 %08X，交给使用者的位置 %d", i, type, app);
            return false;
        }
        if (button) {
            loB = std::min(loB, at);
            hiB = std::max(hiB, at + 1);
        } else {
            loA = std::min(loA, at);
            hiA = std::max(hiA, at + 4);
        }
    }
    if (loA > hiA) loA = hiA = 0;
    if (loB > hiB) loB = hiB = 0;
    c.loA = loA, c.hiA = hiA, c.loB = loB, c.hiB = hiB;

    uint64_t ids = 0;
    if (m.Get(c.callback + kCbReportIds, ids) && m.HeapEnd(ids, true) >= ids + kIdsLooked) {
        uint8_t t[kIdsLooked] = {};
        if (m.Read(ids, t, sizeof t)) {
            c.idsRead = true;
            for (int i = 0; i < kIdsLooked; i++) c.ids[i] = t[i] != 0;
        }
    }
    return true;
}

// The PS5 pad over Bluetooth as it was found (doc/settings-protocol.md 7.13): the game's memory is written only
// when what Resolve worked out is exactly this.
bool IsKnownLayout(const Chain& c, std::wstring& why)
{
    static const int kAxes[6] = { 0x0C, 0x08, 0x04, 0x18, 0x14, 0x00 };
    if (c.size != 0x98) {
        why = Fmt(L"状态是 0x%X 字节，不是 0x98", c.size);
        return false;
    }
    for (int a = 0; a < 6; a++)
        if (c.axisAt[a] != kAxes[a]) {
            why = Fmt(L"第 %d 根轴在 +0x%02X，不是 +0x%02X", a, c.axisAt[a], kAxes[a]);
            return false;
        }
    if (c.axisAt[6] >= 0 || c.axisAt[7] >= 0 || c.povAt[0] != 0x10 || c.povAt[1] >= 0) {
        why = L"十字键或者滑杆的位置不一样";
        return false;
    }
    for (int b = 0; b < 32; b++)
        if (c.buttonAt[b] != (b < 14 ? 0x88 + b : -1)) {
            why = Fmt(L"按键 %d 的位置不一样（%d）", b, c.buttonAt[b]);
            return false;
        }
    if (c.loA != 0 || c.hiA != 0x1C || c.loB != 0x88 || c.hiB != 0x96) {
        why = L"要写的两段不是 +0x00..+0x1C 和 +0x88..+0x96";
        return false;
    }
    if (!c.idsRead) {
        why = L"DirectInput 认哪些报告号，读不出来";
        return false;
    }
    if (!c.ids[0x01] || c.ids[0x31]) {
        why = c.ids[0x31] ? L"DirectInput 自己认得报告 31：它会和本程序同时写" : L"DirectInput 不认报告 01";
        return false;
    }
    return true;
}

// The controls into a copy of DirectInput's state.
void PutJoy(const Chain& c, const JoyState& j, uint8_t* state)
{
    for (int a = 0; a < 6; a++)
        if (c.axisAt[a] >= 0) memcpy(state + c.axisAt[a], &j.axis[a], 4);
    for (int s = 0; s < 2; s++)
        if (c.axisAt[6 + s] >= 0) memcpy(state + c.axisAt[6 + s], &j.slider[s], 4);
    for (int p = 0; p < 4; p++)
        if (c.povAt[p] >= 0) memcpy(state + c.povAt[p], &j.pov[p], 4);
    for (int b = 0; b < 32; b++)
        if (c.buttonAt[b] >= 0) state[c.buttonAt[b]] = j.button[b];
}

// ---------------------------------------------------------------- where a pad's input goes in the game

struct Target {
    DWORD pid = 0;                  // the game `dinput` was looked up in
    Range dinput;
    bool own = false, several = false;      // what FindDirectInput said of `dinput`
    Mem mem;
    LiveGame::PadRecord record;
    Chain chain;
    std::vector<uint8_t> image;     // DirectInput's state of the pad, as it was read and then written
};

// Finds the pad in the running game, all the way to DirectInput's state of it, with every check there is. False
// with what is in the way.
bool Attach(LiveGame& game, const std::wstring& path, Target& t, Info::State& state, std::wstring& why)
{
    why.clear();
    const LiveGame::State gs = game.Open();
    // A game that runs but cannot be written, or is not the build this program knows, reads its pads itself: that
    // is not the same as no game (see MayTake, GameRefuses).
    if (gs == LiveGame::NoAccess || (gs == LiveGame::Ready && !game.Writable())) {
        state = Info::NoAccess;
        return false;
    }
    if (gs == LiveGame::WrongBuild) {
        state = Info::Unknown;
        why = L"不是本工具认得的游戏版本";
        return false;
    }
    if (gs != LiveGame::Ready) {
        state = Info::NoGame;       // none, or one that is still starting
        return false;
    }
    LiveGame::PadRecord record;
    if (!game.FindPadRecord(path, record)) {
        state = Info::NotHeld;
        return false;
    }
    if (t.pid != game.Pid()) {
        t.pid = 0;
        if (!FindDirectInput(game.Pid(), t.dinput, t.own, t.several)) {
            state = Info::NotHeld;      // the game is still starting
            return false;
        }
        // (One that is not Windows' own may be all the game has loaded so far: it is looked for again next time.)
        if (t.own) t.pid = game.Pid();
    }
    Mem mem;
    mem.process = game.Process();
    Chain chain;
    if (!Resolve(mem, t.dinput, record.device, chain, why) || !IsKnownLayout(chain, why)) {
        state = Info::Unknown;
        return false;
    }
    std::vector<uint8_t> image(chain.size);
    if (!mem.Read(chain.state, image.data(), image.size())) {
        state = Info::NotHeld;
        return false;
    }
    t.mem = mem;
    t.record = record;
    t.chain = chain;
    t.image.swap(image);
    return true;
}

// Whether everything between the game's record of the pad and DirectInput's state is still what Attach found.
bool Holds(const LiveGame& game, const Target& t)
{
    uint64_t callback = 0;
    uint8_t raw[0x14] = {};
    uint64_t state = 0;
    uint32_t size = 0;
    if (!game.PadRecordHolds(t.record) || !t.mem.Get(t.chain.device + kDevCallback, callback) || callback != t.chain.callback ||
        !t.mem.Read(callback + kCbState, raw, sizeof raw))
        return false;
    memcpy(&state, raw, 8);
    memcpy(&size, raw + 16, 4);
    return state == t.chain.state && size == t.chain.size;
}

// Whether the two stretches of DirectInput's state still hold what was last written there.
bool Untouched(const Target& t)
{
    const Chain& c = t.chain;
    std::vector<uint8_t> now(c.size);
    return t.mem.Read(c.state, now.data(), now.size()) && memcmp(now.data() + c.loA, t.image.data() + c.loA, c.hiA - c.loA) == 0 &&
           memcmp(now.data() + c.loB, t.image.data() + c.loB, c.hiB - c.loB) == 0;
}

// Writes the controls into DirectInput's state: the two stretches of it that hold them, and nothing else. Right
// before each of the two the device is looked at once more: DirectInput takes the device's link to its state
// away before it frees anything. Call after Holds.
bool Write(Target& t, const JoyState& j)
{
    const Chain& c = t.chain;
    PutJoy(c, j, t.image.data());
    uint64_t callback = 0;
    if (!t.mem.Get(c.device + kDevCallback, callback) || callback != c.callback) return false;
    if (!t.mem.Write(c.state + c.loA, t.image.data() + c.loA, c.hiA - c.loA)) return false;
    if (!t.mem.Get(c.device + kDevCallback, callback) || callback != c.callback) return false;
    return t.mem.Write(c.state + c.loB, t.image.data() + c.loB, c.hiB - c.loB);
}

// ---------------------------------------------------------------- the pad's place in Windows

// The pad's Bluetooth address, and whether the computer has a link to it right now (a paired pad stays a device
// of the computer while it is switched off): both as devices.h has them, where the list of pads asks the same.
uint64_t AddressOf(const std::wstring& hidPath)
{
    return BluetoothAddressOf(hidPath);
}

bool LinkUp(uint64_t address, unsigned long& node)
{
    return BluetoothLinkUp(address, node);
}

// Tells the computer's Bluetooth radio to drop the link to one device: for the pad that is the same as being
// switched off (tried 2026-12-19: its lights went out, and it came back with the PS key, reporting the short
// way). The functions that find the radio are taken from Windows at run time, so that the program starts on a
// computer without them.
bool DropLink(uint64_t address, DWORD& error)
{
    struct FindParams {
        DWORD size;
    };
    typedef HANDLE(WINAPI * FindFirst)(const FindParams*, HANDLE*);
    typedef BOOL(WINAPI * FindNext)(HANDLE, HANDLE*);
    typedef BOOL(WINAPI * FindClose)(HANDLE);
    error = 0;
    HMODULE lib = LoadLibraryExW(L"bthprops.cpl", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) {
        error = GetLastError();
        return false;
    }
    const FindFirst first = (FindFirst)(void*)GetProcAddress(lib, "BluetoothFindFirstRadio");
    const FindNext next = (FindNext)(void*)GetProcAddress(lib, "BluetoothFindNextRadio");
    const FindClose close = (FindClose)(void*)GetProcAddress(lib, "BluetoothFindRadioClose");
    bool done = false;
    if (!first || !next || !close) {
        error = ERROR_PROC_NOT_FOUND;
    } else {
        FindParams params = { sizeof params };
        HANDLE radio = nullptr;
        HANDLE find = first(&params, &radio);
        if (!find) {
            error = GetLastError();
        } else {
            do {
                DWORD n = 0;
                ULONGLONG a = address;
                if (DeviceIoControl(radio, 0x41000C /* IOCTL_BTH_DISCONNECT_DEVICE */, &a, sizeof a, nullptr, 0, &n, nullptr)) done = true;
                else error = GetLastError();
                CloseHandle(radio);
            } while (!done && next(find, &radio));
            close(find);
        }
    }
    FreeLibrary(lib);
    return done;
}

// ---------------------------------------------------------------- what the rest of the program may know

struct Known {
    std::wstring path;
    bool live = false;          // a Radio is at work on it
    bool stale = false;         // DirectInput's own state of the pad is not to be believed: `joy` is (see Controls)
    JoyState joy = AtRest();    // what the pad's controls are doing; at rest when it says nothing
    Info info;
    // Once no Radio is at work on it any more: until the pad is back the short way.
    uint64_t address = 0;
    unsigned long node = 0;
    bool wentDown = false;      // its Bluetooth link was seen down since
    ULONGLONG upSince = 0;      // ... and up again from then on
    ULONGLONG looked = 0;       // when the link was last looked at
    ULONGLONG since = 0;        // without an address: since when it is waited for
    // When the computer dropped the link itself, the pad's device goes away for good a moment later (Windows
    // takes it off its list, and a new DirectInput device is made when the pad comes back): from this time on
    // DirectInput is believed again. 0: not so.
    ULONGLONG until = 0;
};
SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<Known> g_known;     // behind the lock

// Under the lock.
Known* FindKnown(const std::wstring& path)
{
    for (Known& k : g_known)
        if (_wcsicmp(k.path.c_str(), path.c_str()) == 0) return &k;
    return nullptr;
}

void EraseKnown(const std::wstring& path)
{
    for (size_t i = 0; i < g_known.size(); i++)
        if (_wcsicmp(g_known[i].path.c_str(), path.c_str()) == 0) {
            g_known.erase(g_known.begin() + i);
            return;
        }
}

// What a Radio's thread tells about its pad.
void Publish(const std::wstring& path, const Info& info, bool stale, const JoyState& joy)
{
    AcquireSRWLockExclusive(&g_lock);
    Known* k = FindKnown(path);
    if (!k) {
        g_known.push_back(Known());
        k = &g_known.back();
        k->path = path;
    }
    k->live = true;
    k->info = info;
    k->stale = stale;
    k->joy = joy;
    ReleaseSRWLockExclusive(&g_lock);
}

// A Radio begins: whether the pad was left in the full format by one before it (and DirectInput still cannot be
// asked about it), and whether its link was seen down since.
bool Inherit(const std::wstring& path, bool& wentDown)
{
    bool stale = false;
    AcquireSRWLockExclusive(&g_lock);
    if (Known* k = FindKnown(path)) {
        // (One whose link the computer dropped has been off since: it reports the short way.)
        stale = k->stale && !(k->until && GetTickCount64() >= k->until);
        wentDown = stale && k->wentDown;
        k->live = true;
        k->until = 0;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return stale;
}

// The Radio is gone. stale: the pad was left in the full format, so DirectInput still cannot be asked about it;
// its controls count as let go until it has been off and on again. dropped: the computer was told to drop the
// pad's link, and did.
void Retire(const std::wstring& path, bool stale, uint64_t address, bool dropped)
{
    AcquireSRWLockExclusive(&g_lock);
    if (!stale) {
        EraseKnown(path);
    } else if (Known* k = FindKnown(path)) {
        k->live = false;
        k->stale = true;
        k->joy = AtRest();
        k->info = Info();
        k->address = address;
        k->node = 0;
        k->wentDown = false;
        k->upSince = k->looked = k->since = 0;
        k->until = dropped ? GetTickCount64() + 3000 : 0;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

// What the pad was last told, so that it is told only what changed.
struct Told {
    bool motors = false;        // a vibration is running
    uint8_t left = 0, right = 0;
    bool crisp = false;
    bool leds = false;
    uint8_t lights = 0;
    int brightness = 0;
    bool setUp = false;         // the light bar's set-up report has gone out ...
    ULONGLONG setUpAt = 0;      // ... then
    bool bar = false;
    uint32_t colour = 0;
    unsigned letGo = 0;
};

} // namespace

bool Lookup(const std::wstring& hidPath, Info& out)
{
    bool found = false;
    AcquireSRWLockShared(&g_lock);
    for (const Known& k : g_known)
        if (k.live && _wcsicmp(k.path.c_str(), hidPath.c_str()) == 0) {
            out = k.info;
            found = true;
        }
    ReleaseSRWLockShared(&g_lock);
    return found;
}

bool MayTake(bool found, Info::State away, bool alone)
{
    return found || (alone && away == Info::NoGame);
}

bool GameRefuses(Info::State away)
{
    return away == Info::Unknown || away == Info::NoAccess;
}

std::wstring StateText(const Info& info)
{
    switch (info.state) {
    case Info::Forwarding: return L"蓝牙转发中";
    case Info::NoGame: return L"等游戏运行";
    case Info::Asleep: return L"手柄没开机";
    case Info::NotHeld: return L"游戏还没认到它";
    case Info::Unknown: return L"这台电脑上对不上，蓝牙下不震动";
    case Info::NoAccess: return L"写不了游戏，蓝牙下不震动";
    case Info::Failed: return L"手柄打不开";
    default: return L"";
    }
}

// For the diagnostics: the modules called dinput8.dll that the game has loaded when there is more than one of
// them or the pad's device was not what is expected - and then also the module that device object's functions are
// in (some other program's, when it wraps the pad). Only reads.
static std::wstring Libraries(const LiveGame& game, const std::wstring& hidPath, bool unknown)
{
    const std::vector<Module> modules = Modules(game.Pid());
    std::wstring named;
    int count = 0;
    for (const Module& m : modules)
        if (!_wcsicmp(m.name.c_str(), kDirectInput)) named += (count++ ? L"、" : L"") + m.path;
    if (!unknown && count < 2) return L"";
    std::wstring out = Fmt(L"；游戏载入了 %d 个 dinput8.dll", count);
    if (count) out += L"（" + named + L"）";
    LiveGame::PadRecord record;
    uint64_t vtable = 0;
    Mem mem;
    mem.process = game.Process();
    if (!unknown || !game.FindPadRecord(hidPath, record) || !mem.Get(record.device, vtable)) return out;
    for (const Module& m : modules)
        if (m.range.Has(vtable)) return out + L"，这只手柄的设备对象是 " + m.path + L" 的";
    return out + L"，这只手柄的设备对象不是哪个模块的";
}

std::wstring Check(const std::wstring& hidPath)
{
    std::wstring out;
    const uint64_t address = AddressOf(hidPath);
    unsigned long node = 0;
    const bool up = LinkUp(address, node);
    out += !address ? L"蓝牙地址找不到" : !node ? L"蓝牙地址找得到，电脑里没有它的蓝牙设备节点" : up ? L"手柄开着" : L"手柄没开机";
    LiveGame game;
    Target target;
    Info info;
    if (Attach(game, hidPath, target, info.state, info.why)) {
        out += Fmt(L"；在游戏里对上了（DirectInput 的状态 0x%X 字节，排法是认得的那一种）：可以转发", target.chain.size);
        out += Libraries(game, hidPath, false);
    } else {
        out += L"；" + (info.state == Info::NoGame ? std::wstring(L"游戏没有在运行（或者还没启动完）") : StateText(info));
        if (!info.why.empty()) out += L"（" + info.why + L"）";
        if (info.state == Info::Unknown) out += Libraries(game, hidPath, true);
    }
    return out;
}

bool Controls(const std::wstring& hidPath, DIJOYSTATE2& st)
{
    if (hidPath.empty()) return false;
    const ULONGLONG now = GetTickCount64();
    JoyState joy = {};
    bool have = false, ask = false;
    uint64_t address = 0;
    unsigned long node = 0;
    AcquireSRWLockExclusive(&g_lock);
    if (Known* k = FindKnown(hidPath)) {
        if (!k->live && k->until && now >= k->until) {
            // Its link was dropped a while ago: whatever DirectInput has of it now is new.
            EraseKnown(hidPath);
        } else if (k->stale) {
            have = true;
            joy = k->joy;
            // Nobody reads the pad any more: it is back the short way once its link has been down and up again.
            if (!k->live && now - k->looked >= 250) {
                k->looked = now;
                ask = true;
                address = k->address;
                node = k->node;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (ask) {
        const bool up = LinkUp(address, node);
        AcquireSRWLockExclusive(&g_lock);
        Known* k = FindKnown(hidPath);
        if (k && !k->live && k->stale) {
            k->node = node;
            bool back = false;
            if (!address) {
                // No way to ask: taken for back after a while.
                if (!k->since) k->since = now;
                back = now - k->since >= 5000;
            } else if (!up) {
                k->wentDown = true;
                k->upSince = 0;
            } else if (k->wentDown) {
                if (!k->upSince) k->upSince = now;
                back = now - k->upSince >= 500;
            }
            if (back) EraseKnown(hidPath);
        }
        ReleaseSRWLockExclusive(&g_lock);
    }
    if (!have) return false;
    memset(&st, 0, sizeof st);
    st.lX = joy.axis[0];
    st.lY = joy.axis[1];
    st.lZ = joy.axis[2];
    st.lRx = joy.axis[3];
    st.lRy = joy.axis[4];
    st.lRz = joy.axis[5];
    for (int i = 0; i < 4; i++) st.rgdwPOV[i] = joy.pov[i];
    memcpy(st.rgbButtons, joy.button, sizeof joy.button);
    return true;
}

// ---------------------------------------------------------------- Radio

Radio::Radio(const std::wstring& hidPath) : path_(hidPath)
{
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = stop_ ? CreateThread(nullptr, 0, Entry, this, 0, nullptr) : nullptr;
}

void Radio::Stop(bool switchOff)
{
    if (thread_) {
        InterlockedExchange(&switchOff_, switchOff ? 1 : 0);
        SetEvent(stop_);
        // Opening the pad can take seconds when it has just gone out of reach.
        WaitForSingleObject(thread_, 10000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
}

void Radio::Vibrate(uint8_t left, uint8_t right, bool crisp)
{
    AcquireSRWLockExclusive(&lock_);
    wants_.left = left;
    wants_.right = right;
    wants_.crisp = crisp;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
}

void Radio::Leds(uint8_t lights, int brightness)
{
    AcquireSRWLockExclusive(&lock_);
    wants_.leds = true;
    wants_.lights = lights;
    wants_.brightness = brightness;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
}

void Radio::Lightbar(uint32_t rgb)
{
    AcquireSRWLockExclusive(&lock_);
    wants_.bar = true;
    wants_.colour = rgb & 0xFFFFFF;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
}

void Radio::LetGo()
{
    AcquireSRWLockExclusive(&lock_);
    const unsigned letGo = wants_.letGo + 1;
    wants_ = Wants();
    wants_.letGo = letGo;
    ReleaseSRWLockExclusive(&lock_);
    InterlockedIncrement(&changes_);
}

DWORD WINAPI Radio::Entry(void* self)
{
    ((Radio*)self)->Run();
    return 0;
}

void Radio::Run()
{
    // Above the rest of the program: what it writes is what the game's players press.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    Log(L"蓝牙转发: 开始照看 %s", path_.c_str());
    const uint64_t address = AddressOf(path_);
    unsigned long node = 0;
    if (!address) Log(L"蓝牙转发: 找不到这只手柄的蓝牙地址：看不出它开没开机，结束时也没法替它关机");

    LiveGame game;              // this thread's own view of the game
    Target target;
    bool found = false;         // the way to DirectInput's state of the pad is known, and was right a moment ago
    ULONGLONG nextLook = 0;     // when the game is looked for again
    ULONGLONG quickUntil = 0;   // ... which is often until then: the game had the pad a moment ago
    Info::State away = Info::NoGame;    // without `found`: what is in the way
    std::wstring awayWhy;

    ds5::Pad pad;
    bool wentDown = false;      // while the pad is not open: its link was seen down ...
    ULONGLONG upSince = 0;      // since when its link has been seen up without a break; half a second of that has to pass
    // The pad may be taken while no game runs (MayTake). Not one that could not be given back by dropping its
    // link; and no more once it had to be given back to a game that reads its pads itself (GameRefuses): it would
    // be switched off again every time that game starts.
    bool alone = address != 0;
    ULONGLONG refusedSince = 0; // while the pad is open: since when a running game has been one that cannot be written to
    // DirectInput holds what the pad last reported the short way - also when a Radio before this one left the pad
    // in the full format.
    bool stale = Inherit(path_, wentDown);
    bool taken = stale;         // the pad reports the full way by this program's doing
    Wants wants;
    LONG seen = -1;
    Told told;
    JoyState joy = AtRest(), written = {};
    bool haveWritten = false;
    ULONGLONG heard = 0;        // when the pad last sent a report
    bool silent = false;        // it has sent none for half a second, and its controls were written as let go
    ULONGLONG asked = 0;        // when its link was last looked at for that
    int shortTakes = 0;         // times in a row it was opened and went on reporting the short way
    int vainTakes = 0;          // times in a row it was opened for nothing: it did not answer, or its device was gone
    ULONGLONG notBefore = 0;    // when it may be opened again after that
    ULONGLONG deadSince = 0;    // since when reading it fails outright (which is not: no report in time)
    ULONGLONG nextSame = 0;     // when it is next looked at whether the game's controller still reads `target`
    unsigned cycle = 0;
    Info info;
    Info::State said = Info::Idle;
    std::wstring saidWhy;
    unsigned long long reports = 0, writes = 0, failed = 0, mended = 0, waited = 0, walks = 0, takes = 0;
    // The game let go of what was found, or is changing its pads: the way is looked for anew, at once and often
    // for a second - the pad's controls stay in the game as they were last written until it is found.
    const auto lost = [&](ULONGLONG now) {
        found = false;
        haveWritten = false;
        nextLook = now + 50;
        quickUntil = now + 1000;
        away = Info::NotHeld;
        awayWhy.clear();
    };

    // Nobody holds anything any more - neither here nor in the game.
    const auto rest = [&] {
        joy = AtRest();
        if (found && !game.PadListBusy(target.record) && Holds(game, target) && Write(target, joy)) {
            written = joy;
            haveWritten = true;
        }
    };
    // The pad was opened for nothing. It is tried again by the next round, but after three times in a row only
    // when a while has passed.
    const auto inVain = [&](ULONGLONG now, const std::wstring& what) {
        pad.Close();
        if (++vainTakes < 3) {
            Log(L"蓝牙转发: %s：马上重新打开", what.c_str());
            return;
        }
        Log(L"蓝牙转发: %s：连着三次了，10 秒后再试", what.c_str());
        vainTakes = 0;
        notBefore = now + 10000;
    };

    // Says what is going on: to the rest of the program, and to the log when it is news.
    const auto tell = [&](Info::State state, const std::wstring& why) {
        info.state = state;
        info.why = why;
        info.gameOnly = !alone;
        info.sending = pad.IsOpen() && pad.CanSend();
        InterlockedExchange(&sending_, info.sending ? 1 : 0);
        Publish(path_, info, stale, joy);
        if (state == said && why == saidWhy) return;
        said = state;
        saidWhy = why;
        Info shown;
        shown.state = state;
        const std::wstring text = state == Info::Idle ? std::wstring(L"没有接管，游戏自己读它") : StateText(shown);
        Log(L"蓝牙转发: %s%s%s", text.c_str(), why.empty() ? L"" : L"：", why.c_str());
    };
    tell(Info::Idle, L"");

    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        const ULONGLONG now = GetTickCount64();

        // ---- the game
        if (found && WaitForSingleObject(game.Process(), 0) != WAIT_TIMEOUT) {
            Log(L"蓝牙转发: 游戏退出了");
            found = false;
            nextLook = now + 1000;
            away = Info::NoGame;
            awayWhy.clear();
        }
        if (found && now >= nextSame) {
            // The game can come to hold the pad twice (LiveGame::MarkSpares). What is written has to be the
            // device the controller reads: when that is the other one now, the place is looked for anew.
            nextSame = now + 1000;
            LiveGame::PadRecord record;
            if (game.FindPadRecord(path_, record) && record.record != target.record.record) {
                Log(L"蓝牙转发: 控制器现在用的是游戏给这只手柄开的另一个设备：改写那一个");
                if (pad.IsOpen() && !game.PadListBusy(target.record) && Holds(game, target)) Write(target, AtRest());
                lost(now);
            }
        }
        if (!found && now >= nextLook) {
            nextLook = now + (now < quickUntil ? 50 : 1000);
            found = Attach(game, path_, target, away, awayWhy);
            haveWritten = false;
            if (found) {
                walks++;
                Log(L"蓝牙转发: 在游戏里对上了这只手柄（进程 %lu，DirectInput 的状态 0x%X 字节）%s", game.Pid(), target.chain.size,
                    !target.several ? L"" : target.own ? L"；游戏里不止一个 dinput8.dll，认的是 Windows 自己的那个"
                                                       : L"；游戏里不止一个 dinput8.dll，没有一个在 Windows 的系统目录里，认的是第一个");
            }
        }

        // ---- the pad
        if (!pad.IsOpen()) {
            // It is opened - which makes it report the full way - once its input can be written into the game,
            // or while there is no game at all (MayTake). A game that is running and cannot be written to reads
            // the pad by itself.
            const bool up = LinkUp(address, node);
            // Once it has been off and on, DirectInput gets real reports from it again. It is left alone for the
            // first half second its link is seen up: a pad that is asked too early does not answer, and Windows
            // may be about to take its device away and set it up anew.
            if (!up) {
                wentDown = true;
                upSince = 0;
            } else if (!upSince) {
                upSince = now;
            }
            const bool settled = up && now - upSince >= 500;
            if (settled && wentDown) stale = taken = wentDown = false;
            const bool may = MayTake(found, away, alone);
            // (No game: that is only worth saying of a pad that waits for one in the full format.)
            Info::State state = found ? Info::Idle : away == Info::NoGame && !taken ? Info::Idle : away;
            std::wstring why = found ? L"" : awayWhy;
            if (!up) {
                state = Info::Asleep;
                why.clear();
            } else if (may && now < notBefore) {
                state = Info::Failed;
                why = L"手柄没有换成完整格式";
            } else if (may && settled && !wentDown) {
                const bool opened = pad.Open(path_, true) && pad.CanSend();
                // Opening asks the pad for its firmware, which is what makes it report the full way. One that did
                // not answer but reports the full way has changed all the same.
                ds5::State first;
                if (opened && (pad.Answered() || (pad.Read(first, 100) && pad.lastReport == 0x31))) {
                    taken = stale = true;
                    wentDown = false;
                    upSince = 0;
                    takes++;
                    told = Told();
                    told.letGo = wants.letGo;
                    heard = asked = GetTickCount64();
                    silent = false;
                    deadSince = 0;
                    haveWritten = false;
                    joy = AtRest();
                    info.firmware = pad.Firmware();
                    refusedSince = 0;
                    Log(found ? L"蓝牙转发: 接管了手柄（固件 %04X）：它改发完整格式，从现在起由本工具读、写给游戏"
                              : L"蓝牙转发: 接管了手柄（固件 %04X）：它改发完整格式，由本工具读；现在没有游戏，等游戏运行了再写给它",
                        pad.Firmware());
                    tell(found ? Info::Forwarding : away, found ? L"" : awayWhy);
                    continue;
                }
                if (opened) {
                    // It has only just come back, or Windows is setting its device up anew (the handles opened
                    // here are dead then). It is not taken, and the game goes on reading it by itself.
                    inVain(now, L"手柄没有回答，没有接管");
                } else {
                    state = Info::Failed;
                    why = Fmt(L"错误 %lu", pad.lastError);
                    pad.Close();
                }
            }
            tell(state, why);
            if (WaitForSingleObject(stop_, 300) == WAIT_OBJECT_0) break;
            continue;
        }

        // ---- a game that reads its pads itself gets this one back
        // The pad was taken while no game ran, or while another one did; the game that runs now cannot be written
        // to, and as long as the pad reports the full way that game does not get its input. After five seconds of
        // that the pad is switched off by dropping its link: switched on again it reports the short way.
        if (!found && GameRefuses(away)) {
            if (!refusedSince) refusedSince = now;
        } else {
            refusedSince = 0;
        }
        if (refusedSince && now - refusedSince >= 5000) {
            Info shown;
            shown.state = away;
            Log(L"蓝牙转发: 运行着的游戏要自己读这只手柄（%s%s%s）：把手柄交还给它", StateText(shown).c_str(), awayWhy.empty() ? L"" : L"：",
                awayWhy.c_str());
            refusedSince = 0;
            alone = false;
            if (pad.CanSend()) pad.Release();
            pad.Flush();
            pad.Close();
            DWORD error = 0;
            if (address && DropLink(address, error)) {
                Log(L"蓝牙转发: 已让电脑断开手柄的蓝牙（手柄关机）；按一下 PS 键重新连上，游戏就能自己读它");
                wentDown = true;
                upSince = 0;
            } else {
                Log(L"蓝牙转发: 没能断开手柄的蓝牙（错误 %lu）：它还在发完整格式，要按住 PS 键约 10 秒关机，再开机", error);
            }
            tell(away, awayWhy);
            continue;
        }

        // ---- what the pad is to do and show
        if (changes_ != seen) {
            AcquireSRWLockExclusive(&lock_);
            seen = changes_;
            wants = wants_;
            ReleaseSRWLockExclusive(&lock_);
        }
        if (wants.letGo != told.letGo) {
            // Everything back as the pad had it; what is wanted from now on is sent anew.
            if (told.motors || told.leds || told.setUp) pad.Release();
            told = Told();
            told.letGo = wants.letGo;
        }
        if ((wants.left || wants.right || told.motors) && (wants.left != told.left || wants.right != told.right || wants.crisp != told.crisp)) {
            pad.crisp = wants.crisp;
            pad.Vibrate(wants.left, wants.right);
            told.motors = wants.left || wants.right;
            told.left = wants.left;
            told.right = wants.right;
            told.crisp = wants.crisp;
        }
        if (wants.leds && (!told.leds || wants.lights != told.lights || wants.brightness != told.brightness)) {
            pad.PlayerLeds(wants.lights, wants.brightness);
            told.leds = true;
            told.lights = wants.lights;
            told.brightness = wants.brightness;
        }
        if (wants.bar) {
            // Over Bluetooth the bar takes a colour only after the pad's own light was put out, and not at once
            // (0.3 s was what was tried).
            if (!told.setUp) {
                pad.LightbarSetup();
                told.setUp = true;
                told.setUpAt = now;
                told.bar = false;
            } else if ((!told.bar || wants.colour != told.colour) && now - told.setUpAt >= 300) {
                pad.Lightbar((uint8_t)(wants.colour >> 16), (uint8_t)(wants.colour >> 8), (uint8_t)wants.colour);
                told.bar = true;
                told.colour = wants.colour;
            }
        }

        // ---- what the pad reports
        ds5::State st;
        if (!pad.Read(st, 50)) {
            // A read that fails outright, not for want of a report: the pad's device is in a bad way. When that
            // goes on the handles are dead: Windows took the device away. With the pad still connected it has set
            // the device up anew, and the next round opens that one.
            const bool outright = pad.lastError != WAIT_TIMEOUT && pad.lastError != ERROR_INVALID_DATA;
            if (!outright) deadSince = 0;
            else if (!deadSince) deadSince = now;
            else if (now - deadSince >= 300) {
                const DWORD error = pad.lastError;
                deadSince = 0;
                rest();
                if (LinkUp(address, node)) {
                    inVain(now, Fmt(L"读不了手柄（错误 %lu），Windows 重建了它的设备", error));
                    tell(Info::Idle, L"");
                } else {
                    pad.Close();
                    wentDown = true;
                    upSince = 0;
                    tell(Info::Asleep, L"");
                }
                continue;
            }
            // (Nor is it tried again at full speed.)
            if (outright && WaitForSingleObject(stop_, 20) == WAIT_OBJECT_0) break;
            const ULONGLONG quiet = GetTickCount64() - heard;
            if (quiet >= 500 && !silent) {
                // Half a second without a report: the pad is gone, and nobody holds anything.
                silent = true;
                rest();
                Log(L"蓝牙转发: 半秒没有收到手柄的报告，按键和摇杆已经写成全部松开");
                tell(info.state, info.why);
            }
            if (quiet >= 500 && now - asked >= 500) {
                asked = now;
                if (address ? !LinkUp(address, node) : quiet >= 5000) {
                    // Switched off, or out of reach. It comes back reporting the short way.
                    pad.Close();
                    wentDown = true;
                    upSince = 0;
                    tell(Info::Asleep, L"");
                }
            }
            continue;
        }
        heard = GetTickCount64();
        silent = false;
        deadSince = 0;
        if (pad.lastReport != 0x31) {
            // The short report: the pad has been off and on again, and DirectInput reads it by itself. It is
            // taken again by the next round - by being opened anew, which is what makes it change - if the game
            // can be written. One that goes on reporting the short way all the same is left alone for a while.
            pad.Close();
            taken = stale = wentDown = false;
            upSince = 0;
            haveWritten = false;
            joy = AtRest();
            if (++shortTakes >= 3) {
                notBefore = now + 10000;
                shortTakes = 0;
                Log(L"蓝牙转发: 手柄打开了三次都还在发短格式：先不动它，10 秒后再试");
            } else {
                Log(L"蓝牙转发: 手柄在发短格式（重新开过机）");
            }
            tell(Info::Idle, L"");
            continue;
        }
        shortTakes = vainTakes = 0;
        reports++;
        joy = FromPad(st);
        if (st.battery >= 0) {
            info.battery = st.battery;
            info.charging = st.power == ds5::State::Charging;
            info.full = st.power == ds5::State::Full;
            InterlockedExchange(&battery_, st.battery);
        }
        tell(found ? Info::Forwarding : away == Info::NoGame ? Info::NoGame : away, found ? L"" : awayWhy);
        if (!found) continue;

        // ---- into the game: when something changed, and every 16th report to see that it is still there
        const bool changed = !haveWritten || !SameJoy(joy, written);
        if (!changed && (++cycle & 15) != 0) continue;
        if (game.PadListBusy(target.record)) {
            // The game is changing its list of devices at this very moment: the next report tries again.
            waited++;
            continue;
        }
        if (!Holds(game, target)) {
            lost(now);
            continue;
        }
        if (!changed) {
            if (Untouched(target)) continue;
            mended++;       // somebody else wrote there: DirectInput itself, with a short report that was still on its way
        }
        if (Write(target, joy)) {
            written = joy;
            haveWritten = true;
            writes++;
        } else {
            failed++;
            lost(now);
        }
    }

    // ---- the end: everything is let go
    if (taken && found && Holds(game, target)) Write(target, AtRest());
    if (pad.IsOpen()) {
        if (pad.CanSend()) pad.Release();
        pad.Flush();
        pad.Close();
    }
    InterlockedExchange(&sending_, 0);
    bool off = false;
    if (taken && switchOff_ && address) {
        DWORD error = 0;
        off = DropLink(address, error);
        Log(off ? L"蓝牙转发: 已让电脑断开手柄的蓝牙（手柄关机）；按一下 PS 键重新连上，游戏就又能自己读它"
                : L"蓝牙转发: 没能断开手柄的蓝牙（错误 %lu）：它还在发完整格式，要按住 PS 键约 10 秒关机，再开机", error);
    }
    Retire(path_, taken, address, off);
    Log(L"蓝牙转发: 结束。接管 %llu 次，读报告 %llu 份，写游戏 %llu 次（失败 %llu，补写 %llu，等游戏 %llu 次），找位置 %llu 次", takes, reports, writes,
        failed, mended, waited, walks);
}

} // namespace forward
