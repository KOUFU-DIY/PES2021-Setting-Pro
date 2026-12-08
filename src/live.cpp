#include "live.h"
#include "log.h"
#include <dbt.h>
#include <tlhelp32.h>

namespace {

// PES2021.exe 1.1.0.0 (458,739,200 bytes, link time 2020-09-14). Everything below is relative to its image base.
const DWORD kTimeDateStamp = 0x5F5ED4BF;
const DWORD kSizeOfImage = 0x1B97C000;

const uint64_t kRvaSettings = 0x36F0570;        // SettingsData, filled once from settings.dat at startup
const uint64_t kRvaAppliedMode = 0x36F0288;     // byte: mode the controller table was last applied for
const uint64_t kRvaPadManager = 0x36F0278;      // pointer to the pad manager
const uint64_t kRvaConfig = 0x3704E38;          // pointer to the config singleton (+0xB0 settings pointer, +0xBA mode byte)

// Start of the "apply controller settings" function, and the instructions in it that read the two bytes above.
const uint64_t kRvaSig1 = 0x402660;
const uint8_t kSig1[] = { 0x48, 0x8B, 0xC4, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8, 0xE8 };
const uint64_t kRvaSig2 = 0x4026BB;
const uint8_t kSig2[] = { 0x0F, 0xB6, 0x88, 0xBA, 0x00, 0x00, 0x00, 0x88, 0x4C, 0x24, 0x31, 0x38, 0x0D, 0xBC, 0xDB, 0x2E, 0x03 };

// Pad manager layout.
const uint64_t kMgrSlotsBegin = 0xD0;           // slot table: 32-byte entries
const uint64_t kMgrSlotsEnd = 0xD8;
const uint64_t kMgrGuidMode = 0xE8;             // byte: slots are matched by GUID
const uint64_t kMgrSource = 0x40;
const uint64_t kMgrLockOwner = 0x10 + 0x10;     // CRITICAL_SECTION at +0x10, its OwningThread field
const uint64_t kMgrPlayersBegin = 0x90;         // per-controller state: 0x68-byte entries
const uint64_t kMgrPlayersEnd = 0x98;

// Per-controller entry.
const uint64_t kPlayerSize = 0x68;
const uint64_t kPlayerPad = 0x00;               // pad object attached to the controller (keyboard, mouse, other follow)
const uint64_t kPlayerMapping = 0x28;           // std::string: buffer or pointer, size at +0x10, capacity at +0x18
const uint64_t kPlayerKinds = 0x50;             // uint32: device kinds the mapping mentions, bit 0 = pad

// What the game makes a controller's mapping string of: for each of the 24 button slots up to five action names,
// each followed by the source "<letter><index>" of the slot's rule.
const uint64_t kRvaActionNames = 0x34456A0;     // 24 rows of 5 pointers
const char kRuleLetters[] = "BAXxPpMmVvHhUDLRK";    // by HidRule::type; types from 0x11 on are "not assigned"

// Pad object layout (the objects the slot table points to).
const uint64_t kPadGuidPtr = 0x20;              // pointer to the device's instance GUID
const uint64_t kPadPathAfterGuid = 0x20;        // the device path (UTF-16) follows the GUID at this distance
const uint64_t kPadConnected = 0x78;            // byte

const uint64_t kRvaNotifyWindow = 0x37F0DE8;    // HWND the game registered for device notifications

// The DirectInput layer below the pad manager (doc/settings-protocol.md, 7.3.6). It keeps the devices it has
// opened in a std::map keyed by the instance GUID each device had when it was opened, and opens a newly arrived
// device only when its GUID is not in the map.
const uint64_t kRvaPadLayer = 0x37F0AF8;        // pointer to the layer
const uint64_t kLayerLockOwner = 0x30 + 0x10;   // CRITICAL_SECTION at +0x30 guards the map, its OwningThread field
const uint64_t kLayerMap = 0x90;                // the map: pointer to the head node, then the number of entries
const uint64_t kRvaPadRecordVtable = 0x2AC7C58; // device records of game controllers start with this
const uint64_t kRecordGuid = 0x30;              // the record's own copy of the GUID; a pad object's kPadGuidPtr points here
const size_t kMaxMapNodes = 64;                 // the game tracks 32 devices at most

// Vibration: 8 "off" bytes, a lock, the table of patterns, then one queue per controller.
const uint64_t kRvaVibration = 0x3704F20;
const size_t kVibrationBlock = 0x150;
const size_t kVibrationQueues = 0x50;           // the queues in that block: 0x20 bytes each, {begin, end, capacity, start time}
const size_t kVibrationStep = 12;               // a queued step: float left, float right, float seconds
const GUID kHidInterfaceClass = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

#pragma pack(push, 1)
struct SlotEntry {
    uint64_t device;        // pad object for device index i, 0 when none
    int32_t slotOfDevice;   // controller slot the device i is bound to, -1 when none
    int32_t deviceOfSlot;   // device index bound to controller slot i, -1 when none
    GUID guid;              // GUID configured for controller slot i
};
#pragma pack(pop)
static_assert(sizeof(SlotEntry) == 32, "SlotEntry must be 32 bytes");

#pragma pack(push, 1)
struct MapNode {            // node of the red-black tree behind std::map<GUID, record*> (MSVC)
    uint64_t left, parent, right;
    uint8_t color, isNil;   // isNil marks the head node, which stands for "no node"
    uint8_t unused[6];
    GUID key;
    uint64_t value;
};
#pragma pack(pop)
static_assert(sizeof(MapNode) == 0x38, "MapNode must be 0x38 bytes");

const uint8_t kDirectInputTail[6] = { 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 };

// DirectInput's instance GUIDs for game controllers all end in "DEST\0\0"; a GUID that does not is a name this
// tool gave a pad inside the game.
bool PrivateGuid(const GUID& g) { return memcmp((const uint8_t*)&g + 10, kDirectInputTail, sizeof kDirectInputTail) != 0; }

// A private name for the pad that the game holds under `key`: the same GUID with other last six bytes, so
// DirectInput can never hand it to a pad. It has to keep the game's map sorted without anything being moved,
// that is, lie strictly between the neighbouring keys `below` and `above` (either may be null). A neighbour
// that begins like `key` is another private name made from the same GUID; of the two gaps next to the key the
// larger one is halved, so there is room however many pads carry names made from one GUID.
bool PrivateKey(const GUID& key, const GUID* below, const GUID* above, GUID& out)
{
    const uint8_t* k = (const uint8_t*)&key;
    auto tail = [](const GUID* g) {
        int64_t t = 0;
        for (int i = 10; i < 16; i++) t = (t << 8) | ((const uint8_t*)g)[i];
        return t;
    };
    const int64_t kDirectInput = 0x444553540000ll;
    const int64_t at = tail(&key);
    // The values that may be used are those strictly between `low` and `high`.
    const int64_t low = below && memcmp(below, k, 10) == 0 ? tail(below) : -1;
    const int64_t high = above && memcmp(above, k, 10) == 0 ? tail(above) : (1ll << 48);
    if (!(low < at && at < high)) return false;
    const int64_t roomBelow = at - low - 1, roomAbove = high - at - 1;
    int64_t t = roomAbove >= roomBelow ? at + (roomAbove + 1) / 2 : at - (roomBelow + 1) / 2;
    if (t == at) return false;      // no room on either side
    if (t == kDirectInput) t += t + 1 < high ? 1 : -1;
    if (!(low < t && t < high) || t == kDirectInput) return false;
    uint8_t b[16];
    memcpy(b, k, sizeof b);
    for (int i = 15; i >= 10; i--) {
        b[i] = (uint8_t)(t & 0xFF);
        t >>= 8;
    }
    memcpy(&out, b, sizeof b);
    return true;
}

const uint8_t kTrigger = 0xFF;      // never a valid mode, so the game re-applies on its next frame

bool SlotTableSane(uint64_t begin, uint64_t end)
{
    if (end <= begin || (end - begin) % sizeof(SlotEntry) != 0) return false;
    uint64_t count = (end - begin) / sizeof(SlotEntry);
    return count >= 8 && count <= 256;
}

DWORD FindProcess(const wchar_t* exeName)
{
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof pe;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

uint64_t FindModuleBase(DWORD pid, const wchar_t* exeName)
{
    uint64_t base = 0;
    for (int attempt = 0; attempt < 5 && !base; attempt++) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_BAD_LENGTH) break;      // ERROR_BAD_LENGTH: module list is changing, try again
            Sleep(10);
            continue;
        }
        MODULEENTRY32W me = {};
        me.dwSize = sizeof me;
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, exeName) == 0) {
                    base = (uint64_t)(uintptr_t)me.modBaseAddr;
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
    }
    return base;
}

std::wstring HexDump(const uint8_t* p, size_t n)
{
    std::wstring s;
    for (size_t i = 0; i < n; i++) {
        if (i && i % 16 == 0) s += L"\r\n        ";
        s += Fmt(L"%02X ", (unsigned)p[i]);
    }
    return s;
}

} // namespace

const wchar_t* LiveGame::StateText(State s)
{
    switch (s) {
    case NotRunning: return L"未运行";
    case NoAccess: return L"运行中，但无法访问（游戏可能以管理员身份运行）";
    case WrongBuild: return L"运行中，但不是已分析的版本（1.1.0.0），不做热更新";
    case NotReady: return L"正在启动";
    case Ready: return L"运行中";
    }
    return L"";
}

bool LiveGame::Read(uint64_t address, void* buf, size_t size) const
{
    SIZE_T got = 0;
    return process_ && ReadProcessMemory(process_, (LPCVOID)(uintptr_t)address, buf, size, &got) && got == size;
}

bool LiveGame::Write(uint64_t address, const void* buf, size_t size) const
{
    SIZE_T put = 0;
    return process_ && writable_ && WriteProcessMemory(process_, (LPVOID)(uintptr_t)address, buf, size, &put) && put == size;
}

void LiveGame::Close()
{
    if (process_) CloseHandle(process_);
    process_ = nullptr;
    pid_ = 0;
    base_ = 0;
    writable_ = false;
    buildOk_ = false;
    namesFail_ = false;
    names_.clear();
}

bool LiveGame::CheckBuild() const
{
    IMAGE_DOS_HEADER dos = {};
    IMAGE_NT_HEADERS64 nt = {};
    if (!ReadValue(base_, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (!ReadValue(base_ + (uint32_t)dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt.FileHeader.TimeDateStamp != kTimeDateStamp || nt.OptionalHeader.SizeOfImage != kSizeOfImage) return false;
    uint8_t a[sizeof kSig1], b[sizeof kSig2];
    if (!Read(base_ + kRvaSig1, a, sizeof a) || memcmp(a, kSig1, sizeof a) != 0) return false;
    if (!Read(base_ + kRvaSig2, b, sizeof b) || memcmp(b, kSig2, sizeof b) != 0) return false;
    return true;
}

LiveGame::State LiveGame::Open()
{
    static const wchar_t kExe[] = L"PES2021.exe";
    DWORD pid = FindProcess(kExe);
    if (!pid) {
        Close();
        return NotRunning;
    }
    if (pid != pid_ || !process_ || WaitForSingleObject(process_, 0) != WAIT_TIMEOUT) {
        Close();
        process_ = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_SUSPEND_RESUME |
            PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        writable_ = process_ != nullptr;
        if (!process_) process_ = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        if (!process_) return NoAccess;
        pid_ = pid;
    }
    if (!base_) {
        base_ = FindModuleBase(pid_, kExe);
        if (!base_) return writable_ ? NotReady : NoAccess;
    }
    if (!buildOk_) {
        buildOk_ = CheckBuild();
        if (!buildOk_) return WrongBuild;
    }
    if (!writable_) return NoAccess;

    // Ready once the game has loaded settings.dat and created its pad manager.
    uint32_t head[2] = {};
    uint64_t manager = 0;
    if (!Read(base_ + kRvaSettings, head, sizeof head) || head[0] != kSettingsMagic || head[1] != kSettingsVersion) return NotReady;
    if (!ReadValue(base_ + kRvaPadManager, manager) || !manager) return NotReady;
    return Ready;
}

bool LiveGame::ReadSettings(SettingsData& s) const
{
    SettingsData tmp;
    if (!Read(base_ + kRvaSettings, &tmp, sizeof tmp) || !SettingsValid(tmp)) return false;
    s = tmp;
    return true;
}

namespace {

bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

const PadDevice* FindPad(const std::vector<PadDevice>& attached, const GUID& g)
{
    for (const PadDevice& d : attached)
        if (GuidEq(d.instance, g)) return &d;
    return nullptr;
}

// True while Windows has the device interface at `path`. Opening it without any access is enough to see that;
// only a plain "not found" counts as gone.
bool InterfacePresent(const std::wstring& path)
{
    if (path.empty()) return true;
    HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    const DWORD error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
}

// The pads of the list that Windows still has. The list was made a moment ago, and a pad that was unplugged
// since must not be taken for one that the game refuses to open. `gone` is set when a pad was left out.
std::vector<PadDevice> StillThere(const std::vector<PadDevice>& listed, bool& gone)
{
    std::vector<PadDevice> present;
    for (const PadDevice& d : listed) {
        // No path: the pad was on its way out while the list was made, and nothing here could tell which of the
        // game's devices it is.
        if (d.path.empty()) continue;
        if (InterfacePresent(d.path)) present.push_back(d);
        else gone = true;
    }
    return present;
}

} // namespace

// The table the game has to hold so that every attached pad of `file` lands on its controller.
// DirectInput numbers pads of one model by position, so the GUID the game got when it opened a pad can differ
// from the GUID a fresh enumeration gives the same pad now. The pad's device path does not change, so the
// game's own GUID is looked up by path.
SettingsData LiveGame::Translate(const SettingsData& file, const std::vector<PadDevice>& attached, const std::vector<GameDevice>& game,
                                 ApplyResult* info) const
{
    SettingsData want = file;
    bool attachedSlot[9] = {};
    for (int n = 1; n <= 8; n++) {
        const PadDevice* pad = GuidIsNull(file.hid[n].guid) ? nullptr : FindPad(attached, file.hid[n].guid);
        if (!pad) continue;
        attachedSlot[n] = true;
        const GameDevice* held = nullptr;
        for (const GameDevice& g : game)
            if (g.hasGuid && SamePath(g.path, pad->path)) held = &g;
        if (!held) {
            if (info) info->missing[n - 1] = true;
            // The game may hold another pad under exactly this GUID (an older numbering). Then it will not open
            // this pad when told about it, and the slot must not carry the GUID or the other pad would take it.
            for (const GameDevice& g : game) {
                if (g.hasGuid && GuidEq(g.guid, file.hid[n].guid)) {
                    want.hid[n].guid = GUID();
                    if (info) info->conflictWith[n - 1] = g.path;
                }
            }
            // One of several pads of its model: the game's own DirectInput may know it under another of the
            // model's GUIDs, and may know another pad under this one. The controller gets its GUID when the game
            // holds the pad and it is plain which one that is.
            if (RegistryModelCount(file.hid[n].guid) > 1) want.hid[n].guid = GUID();
            continue;
        }
        if (!GuidEq(held->guid, file.hid[n].guid)) {
            want.hid[n].guid = held->guid;
            if (info) info->translated[n - 1] = true;
        }
    }
    // A controller kept for a pad that is not connected. When the pad is one of several of its model, its GUID
    // does not say which pad will carry it next (DirectInput numbers them by position), and the game would put
    // whatever pad arrives with that GUID on the controller, before this tool can tell which pad it is. Such
    // a controller gets no GUID in the game; its pad is bound when it is back and recognised.
    for (int n = 1; n <= 8; n++)
        if (!attachedSlot[n] && !GuidIsNull(want.hid[n].guid) && RegistryModelCount(want.hid[n].guid) > 1) want.hid[n].guid = GUID();
    // A GUID kept for a pad that is not connected must not collide with a GUID the game uses for a connected one.
    for (int n = 1; n <= 8; n++) {
        if (attachedSlot[n] || GuidIsNull(want.hid[n].guid)) continue;
        for (int m = 1; m <= 8; m++)
            if (attachedSlot[m] && GuidEq(want.hid[m].guid, want.hid[n].guid)) want.hid[n].guid = GUID();
    }
    return want;
}

namespace {

// The game's device number of the connected pad that controller n of `file` is meant for; -1 when the controller
// is empty, its pad is not connected, or the game does not hold the pad.
int WantedDevice(const SettingsData& file, int n, const std::vector<PadDevice>& attached, const std::vector<LiveGame::GameDevice>& game)
{
    const PadDevice* pad = GuidIsNull(file.hid[n].guid) ? nullptr : FindPad(attached, file.hid[n].guid);
    if (!pad) return -1;
    int device = -1;
    for (const LiveGame::GameDevice& g : game)
        if (g.hasGuid && g.connected && SamePath(g.path, pad->path)) device = g.index;
    return device;
}

// The table for the light way. A controller without a pad keeps whatever button mapping the game has for it:
// the game does not use the mapping of an empty controller, and replacing it is exactly what the light way
// often cannot do - the controller's string was sized for the pad that sat there, and the default mapping an
// empty controller has in the file is longer. The next pad that sits down brings its own mapping.
SettingsData KeepVacantRules(const SettingsData& want, const SettingsData& mem)
{
    SettingsData out = want;
    for (int n = 1; n <= 8; n++)
        if (GuidIsNull(out.hid[n].guid)) memcpy(out.hid[n].rule, mem.hid[n].rule, sizeof out.hid[n].rule);
    return out;
}

// True for a device the game still holds although Windows no longer has it: a pad that was unplugged a moment
// ago. The game lets go of it by itself, up to a second or two later (wireless pads). Until then it must not
// be taken for a pad in use.
bool Leaving(const LiveGame::GameDevice& g, const std::vector<PadDevice>& attached)
{
    if (g.path.empty()) return false;       // could not be read: unknown, not gone
    for (const PadDevice& d : attached)
        if (SamePath(d.path, g.path)) return false;
    // Not on the list. A device that Windows still has is one this tool does not list, not one that is leaving.
    return !InterfacePresent(g.path);
}

// True for a pad that the game holds under a real GUID although its model has several pads.
// The GUIDs of such a model do not stay with the pads (DirectInput numbers them by position), and the game uses
// them twice: it opens an arriving pad only when its GUID is not in the game's books yet, and it puts an arriving
// pad on the controller that carries its GUID. So a real GUID in the books keeps another pad out, and a real
// GUID left on the controller of a pad that was just unplugged draws the next pad that happens to get it onto
// that controller. A pad with a private GUID does neither; which controller a pad of such a model belongs to
// is settled by this tool alone, by the pad's device path. See RenameDevices.
bool WantsPrivateName(const LiveGame::GameDevice& g, const std::vector<PadDevice>& attached)
{
    if (!g.hasGuid || g.path.empty() || PrivateGuid(g.guid)) return false;
    for (const PadDevice& d : attached)
        if (SamePath(d.path, g.path)) return RegistryModelCount(d.instance) > 1;
    return false;
}

} // namespace

bool LiveGame::InSync(const SettingsData& file, const std::vector<PadDevice>& listed)
{
    SettingsData mem;
    std::vector<GameDevice> game;
    if (!ReadSettings(mem) || !ReadDevices(game)) return false;
    bool gone = false;
    const std::vector<PadDevice> attached = StillThere(listed, gone);
    ApplyResult info;
    const SettingsData want = KeepVacantRules(Translate(file, attached, game, &info), mem);
    for (bool m : info.missing)
        if (m) return false;
    if (memcmp(mem.hid, want.hid, sizeof mem.hid) != 0) return false;
    // A pad of a model with several pads that still stands in the game's books under its real GUID.
    if (!namesFail_)
        for (const GameDevice& g : game)
            if (WantsPrivateName(g, attached)) return false;
    // The table alone is not enough: a pad the game found before its GUID was in the table sits nowhere.
    for (int n = 1; n <= 8; n++) {
        int bound = -1;
        for (const GameDevice& g : game)
            if (g.slot == n - 1 && !Leaving(g, attached)) bound = g.index;
        if (bound != WantedDevice(file, n, attached, game)) return false;
    }
    return true;
}

// ---------------------------------------------------------------- the light way

bool LiveGame::ReadController(uint64_t manager, int slot, ControllerState& c) const
{
    c = ControllerState();
    uint64_t begin = 0, end = 0;
    if (!ReadValue(manager + kMgrPlayersBegin, begin) || !ReadValue(manager + kMgrPlayersEnd, end) || end <= begin) return false;
    if (slot < 0 || (uint64_t)slot >= (end - begin) / kPlayerSize) return false;
    c.at = begin + (uint64_t)slot * kPlayerSize;
    uint64_t text[4] = {};      // std::string: 16 bytes holding the characters or a pointer to them, then size and capacity
    if (!ReadValue(c.at + kPlayerPad, c.pad) || !ReadValue(c.at + kPlayerKinds, c.kinds) || !Read(c.at + kPlayerMapping, text, sizeof text))
        return false;
    const uint64_t size = text[2];
    c.capacity = text[3];
    if (c.capacity > 0x4000 || size > c.capacity) return false;
    c.textAt = c.capacity >= 16 ? text[0] : c.at + kPlayerMapping;
    c.mapping.assign((size_t)size, '\0');
    return size == 0 || Read(c.textAt, &c.mapping[0], (size_t)size);
}

// Reads the game's table of action names, once per game process. False when it does not look as expected.
bool LiveGame::ActionNames()
{
    if (names_.size() == 24) return true;
    uint64_t rows[24][5] = {};
    if (!Read(base_ + kRvaActionNames, rows, sizeof rows)) return false;
    std::vector<std::vector<std::string>> names(24);
    for (int slot = 0; slot < 24; slot++) {
        for (uint64_t at : rows[slot]) {
            if (!at) continue;
            char text[8] = {};
            if (!Read(at, text, sizeof text - 1)) return false;
            // A letter and a number, like "B19" or "P4".
            const size_t length = strlen(text);
            if (length < 2 || length > 4 || text[0] < 'A' || text[0] > 'Z') return false;
            for (size_t i = 1; i < length; i++)
                if (text[i] < '0' || text[i] > '9') return false;
            names[slot].push_back(text);
        }
        if (names[slot].empty()) return false;
    }
    if (names[0][0] != "B0") return false;
    names_.swap(names);
    return true;
}

// The part of a controller's mapping string that comes from its 24 rules, exactly as the game builds it.
std::string LiveGame::PadMapping(const HidRule rule[24]) const
{
    std::string text;
    if (names_.size() != 24) return text;
    for (int slot = 0; slot < 24; slot++) {
        if (rule[slot].type >= sizeof kRuleLetters - 1) continue;
        char source[8];
        sprintf_s(source, "%c%u", kRuleLetters[rule[slot].type], (unsigned)rule[slot].index);
        for (const std::string& name : names_[slot]) text += name + source;
    }
    return text;
}

struct LiveGame::LightPlan {
    struct Step {
        int slot = 0;               // controller, 0-based
        bool setGuid = false;       // the slot gets the GUID of the wanted table
        int bindDevice = -1;        // device number to put on the controller, -1 = none
        uint64_t device = 0;        // the pad object that has this number (so that no other pad is taken for it)
        bool setMapping = false;    // the controller's mapping string is replaced
        std::string mapping;        // its new content
        uint64_t textAt = 0;        // where its characters are, and how many fit there
        uint64_t capacity = 0;
    };
    std::vector<Step> steps;
    bool settingsDiffer = false;    // the settings in the game's memory are not the wanted table
    std::wstring why;               // when the light way is not possible: what stands in the way
    bool changing = false;          // ... and it is only that the game's pads are changing right now: look again

    bool Empty() const { return steps.empty() && !settingsDiffer; }
};

// Works out what has to be written so that the game holds `want` and has every connected pad on its controller,
// without touching a controller that already has its pad. False when that is not possible: a pad in use has to
// change its controller or its mapping, which only the game's own re-apply can do.
bool LiveGame::PlanLight(const SettingsData& mem, const SettingsData& file, const SettingsData& want, const std::vector<PadDevice>& attached,
                         const std::vector<GameDevice>& game, LightPlan& plan)
{
    plan = LightPlan();
    uint64_t manager = 0, begin = 0, end = 0;
    uint8_t guidMode = 0;
    if (!ReadValue(base_ + kRvaPadManager, manager) || !manager || !ReadValue(manager + kMgrSlotsBegin, begin) ||
        !ReadValue(manager + kMgrSlotsEnd, end) || !SlotTableSane(begin, end) || !ReadValue(manager + kMgrGuidMode, guidMode)) {
        plan.why = L"读不到游戏的手柄表";
        return false;
    }
    const size_t count = (size_t)((end - begin) / sizeof(SlotEntry));
    std::vector<SlotEntry> table(count);
    if (!Read(begin, table.data(), count * sizeof(SlotEntry))) {
        plan.why = L"读不到游戏的手柄表";
        return false;
    }
    plan.settingsDiffer = memcmp(mem.hid, want.hid, sizeof mem.hid) != 0;
    if (memcmp(mem.hid[0].rule, want.hid[0].rule, sizeof mem.hid[0].rule) != 0) {
        plan.why = L"键盘的按键映射变了";
        return false;
    }
    if (!guidMode) {
        // The game was started with an empty table: controller n simply takes the n-th device, and single pads
        // cannot be placed. Nothing to do as long as the table stays empty.
        bool anyGuid = false;
        for (int n = 1; n <= 8; n++) anyGuid = anyGuid || !GuidIsNull(want.hid[n].guid);
        if (!anyGuid && !plan.settingsDiffer) return true;
        plan.why = L"游戏启动时手柄表是空的，还没有按手柄逐个匹配";
        return false;
    }
    if (!ActionNames()) {
        plan.why = L"读不到游戏的按键名称表";
        return false;
    }

    for (int n = 1; n <= 8; n++) {
        const int c = n - 1;
        LightPlan::Step step;
        step.slot = c;
        const int wanted = WantedDevice(file, n, attached, game);
        bool leaving = false;
        for (const GameDevice& g : game)
            if (g.index == table[c].deviceOfSlot && Leaving(g, attached)) leaving = true;
        if (leaving) {
            // The pad on this controller was unplugged a moment ago and the game has not let go of it yet.
            // Nothing is to be done for it; whatever else this controller needs has to wait until it is gone.
            if (wanted != -1 || !GuidEq(table[c].guid, want.hid[n].guid) ||
                memcmp(mem.hid[n].rule, want.hid[n].rule, sizeof mem.hid[n].rule) != 0) {
                plan.why = L"游戏里的手柄状态正在变化";
                plan.changing = true;
                return false;
            }
            continue;
        }
        if (table[c].deviceOfSlot != wanted) {
            if (table[c].deviceOfSlot != -1) {
                plan.why = Fmt(L"控制器 %d 上正在用的手柄要换走", n);
                return false;
            }
            if ((size_t)wanted >= count || !table[wanted].device) {
                plan.why = L"游戏里的手柄状态正在变化";
                plan.changing = true;
                return false;
            }
            if (table[wanted].slotOfDevice != -1) {
                plan.why = Fmt(L"控制器 %d 的手柄现在坐在控制器 %d，要换位", n, table[wanted].slotOfDevice + 1);
                return false;
            }
            step.bindDevice = wanted;
            step.device = table[wanted].device;
        }
        ControllerState now;
        if (!ReadController(manager, c, now)) {
            plan.why = Fmt(L"读不到控制器 %d 的状态", n);
            return false;
        }
        if (step.bindDevice >= 0 && now.pad) {
            plan.why = Fmt(L"控制器 %d 上已经接着别的手柄", n);
            return false;
        }
        // The controller holds the string made from its rules, followed on controller 1 by the keyboard's part.
        const std::string memPad = PadMapping(mem.hid[n].rule), wantPad = PadMapping(want.hid[n].rule);
        if (now.mapping.compare(0, memPad.size(), memPad) != 0) {
            // Not what the settings in memory produce: leave it alone, which is fine only if it need not change.
            if (wantPad != memPad || step.bindDevice >= 0) {
                plan.why = Fmt(L"控制器 %d 的映射和预期的不一样", n);
                return false;
            }
        } else if (wantPad != memPad) {
            const std::string text = wantPad + now.mapping.substr(memPad.size());
            if (now.pad) {
                plan.why = Fmt(L"控制器 %d 上正在用的手柄换了按键映射", n);
                return false;
            }
            // The game derives the kinds of device a controller takes from the string: do not change that here.
            if (now.capacity < 16 || text.size() > now.capacity || wantPad.empty() || memPad.empty()) {
                plan.why = Fmt(L"控制器 %d 的新映射放不进游戏里现有的位置", n);
                return false;
            }
            step.setMapping = true;
            step.mapping = text;
            step.textAt = now.textAt;
            step.capacity = now.capacity;
        }
        if (step.bindDevice >= 0 && !(now.kinds & 1)) {
            plan.why = Fmt(L"控制器 %d 的映射里没有手柄按键", n);
            return false;
        }
        step.setGuid = !GuidEq(table[c].guid, want.hid[n].guid);
        if (step.setGuid || step.setMapping || step.bindDevice >= 0) plan.steps.push_back(step);
    }
    return true;
}

// Under a brief suspension of the game, at a moment when no thread is inside the pad manager, writes what the
// game itself would have written had it found these pads matching: the GUIDs of the slots, which device belongs
// to which slot, and - for a controller without a pad - the mapping its next pad gets. Nothing is re-applied,
// so every controller that has its pad keeps it; on its next frame the game attaches the newly bound pads.
// Returns 1 when done, 0 when the game is no longer in the state the plan was made for (nothing was written),
// -1 when a write failed.
int LiveGame::ApplyLight(const SettingsData& want, const LightPlan& plan)
{
    typedef LONG(NTAPI * NtProcessCall)(HANDLE);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtProcessCall suspend = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtSuspendProcess") : nullptr;
    NtProcessCall resume = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtResumeProcess") : nullptr;
    if (!suspend || !resume) return 0;

    std::vector<SlotEntry> table(256);
    std::vector<ControllerState> now(plan.steps.size());
    // Nothing in the loop may wait for the game: it is frozen between suspend and resume.
    for (int attempt = 0; attempt < 100; attempt++) {
        if (suspend(process_) < 0) return 0;
        int result = 0;
        bool busy = false;
        uint64_t manager = 0, owner = 0, begin = 0, end = 0;
        uint8_t guidMode = 0;
        if (ReadValue(base_ + kRvaPadManager, manager) && manager && ReadValue(manager + kMgrLockOwner, owner) &&
            ReadValue(manager + kMgrSlotsBegin, begin) && ReadValue(manager + kMgrSlotsEnd, end) && SlotTableSane(begin, end) &&
            ReadValue(manager + kMgrGuidMode, guidMode)) {
            busy = owner != 0;      // a thread is inside the manager: let it finish and try again
            const size_t count = (size_t)((end - begin) / sizeof(SlotEntry));
            if (!busy && Read(begin, table.data(), count * sizeof(SlotEntry))) {
                // The plan was made a moment ago; it must still fit what is there now.
                bool fits = guidMode != 0;
                for (size_t i = 0; fits && i < plan.steps.size(); i++) {
                    const LightPlan::Step& s = plan.steps[i];
                    fits = ReadController(manager, s.slot, now[i]);
                    if (fits && s.bindDevice >= 0)
                        fits = (size_t)s.bindDevice < count && table[s.bindDevice].device == s.device && table[s.bindDevice].slotOfDevice == -1 &&
                               table[s.slot].deviceOfSlot == -1 && !now[i].pad;
                    if (fits && s.setMapping)
                        fits = !now[i].pad && now[i].textAt == s.textAt && now[i].capacity == s.capacity && s.mapping.size() <= s.capacity;
                }
                if (fits) {
                    bool ok = Write(base_ + kRvaSettings + offsetof(SettingsData, hid), want.hid, sizeof want.hid);
                    for (size_t i = 0; i < plan.steps.size(); i++) {
                        const LightPlan::Step& s = plan.steps[i];
                        const uint64_t slotAt = begin + (uint64_t)s.slot * sizeof(SlotEntry);
                        if (s.setMapping) {
                            const uint64_t size = s.mapping.size();
                            ok = ok && Write(s.textAt, s.mapping.c_str(), s.mapping.size() + 1) &&
                                 Write(now[i].at + kPlayerMapping + 0x10, &size, sizeof size);
                        }
                        if (s.setGuid)
                            ok = ok && Write(slotAt + offsetof(SlotEntry, guid), &want.hid[s.slot + 1].guid, sizeof(GUID));
                        if (s.bindDevice >= 0) {
                            const int32_t device = s.bindDevice, slot = s.slot;
                            ok = ok && Write(slotAt + offsetof(SlotEntry, deviceOfSlot), &device, sizeof device) &&
                                 Write(begin + (uint64_t)device * sizeof(SlotEntry) + offsetof(SlotEntry, slotOfDevice), &slot, sizeof slot);
                        }
                    }
                    result = ok ? 1 : -1;
                }
            }
        }
        resume(process_);
        if (result != 0) return result;
        if (!busy) return 0;
        Sleep(1);
    }
    return 0;
}

void LiveGame::ReadBound(bool bound[8]) const
{
    uint64_t manager = 0, begin = 0, end = 0;
    if (!ReadValue(base_ + kRvaPadManager, manager) || !manager || !ReadValue(manager + kMgrSlotsBegin, begin) ||
        !ReadValue(manager + kMgrSlotsEnd, end) || !SlotTableSane(begin, end))
        return;
    for (int n = 0; n < 8; n++) {
        int32_t device = -1;
        ReadValue(begin + (uint64_t)n * sizeof(SlotEntry) + offsetof(SlotEntry, deviceOfSlot), device);
        bound[n] = device >= 0;
    }
}

HWND LiveGame::GameWindow() const
{
    // The window the game registered for device notifications.
    uint64_t value = 0;
    HWND hwnd = ReadValue(base_ + kRvaNotifyWindow, value) ? (HWND)(uintptr_t)value : nullptr;
    DWORD owner = 0;
    if (hwnd && IsWindow(hwnd) && GetWindowThreadProcessId(hwnd, &owner) && owner == pid_) return hwnd;
    return nullptr;
}

// Tells the game that the HID device at `path` has arrived, exactly as Windows does when a pad is plugged in.
// The game then looks the device up and opens it, unless it already holds a device under the same GUID.
bool LiveGame::AnnounceDevice(const std::wstring& path) const
{
    HWND hwnd = GameWindow();
    if (!hwnd || path.empty()) return false;
    const size_t size = offsetof(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name) + (path.size() + 1) * sizeof(wchar_t);
    std::vector<BYTE> buf(size);
    DEV_BROADCAST_DEVICEINTERFACE_W* d = (DEV_BROADCAST_DEVICEINTERFACE_W*)buf.data();
    d->dbcc_size = (DWORD)size;
    d->dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    d->dbcc_classguid = kHidInterfaceClass;
    memcpy(d->dbcc_name, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(hwnd, WM_DEVICECHANGE, DBT_DEVICEARRIVAL, (LPARAM)d, SMTO_ABORTIFHUNG, 1000, &result) != 0;
}

// A device path stored in the game (UTF-16). The string may end close to the end of a memory block, so as much
// is read as there is.
std::wstring LiveGame::ReadPathAt(uint64_t address) const
{
    wchar_t path[MAX_PATH] = L"";
    for (size_t chars = MAX_PATH - 1; chars >= 32; chars /= 2) {
        if (Read(address, path, chars * sizeof(wchar_t))) break;
        path[0] = 0;
    }
    path[MAX_PATH - 1] = 0;
    return path;
}

// The map of opened devices in the game's DirectInput layer, in key order. False when it cannot be read or is
// not consistent in itself - which is also the case in the instant in which the game inserts or removes a
// device: every node has to hang where its parent says, the keys have to rise, the count has to be right.
bool LiveGame::ReadDeviceMap(std::vector<MapEntry>& out) const
{
    out.clear();
    uint64_t layer = 0, head = 0, size = 0;
    if (!ReadValue(base_ + kRvaPadLayer, layer) || !layer || !ReadValue(layer + kLayerMap, head) || !head ||
        !ReadValue(layer + kLayerMap + 8, size) || size > kMaxMapNodes)
        return false;
    MapNode sentinel = {};
    if (!ReadValue(head, sentinel) || !sentinel.isNil) return false;

    struct Pending {
        uint64_t at;
        MapNode node;
    };
    std::vector<Pending> stack;
    uint64_t at = sentinel.parent, parent = head;       // the root hangs off the head node
    while (at != head || !stack.empty()) {
        while (at != head) {
            Pending p = {};
            p.at = at;
            if (stack.size() > kMaxMapNodes || !ReadValue(at, p.node) || p.node.isNil || p.node.parent != parent) return false;
            stack.push_back(p);
            parent = at;
            at = p.node.left;
        }
        const Pending p = stack.back();
        stack.pop_back();
        if (out.size() >= size) return false;
        if (!out.empty() && memcmp(&out.back().key, &p.node.key, sizeof(GUID)) >= 0) return false;
        MapEntry e;
        e.node = p.at;
        e.key = p.node.key;
        e.record = p.node.value;
        out.push_back(e);
        parent = p.at;
        at = p.node.right;
    }
    return out.size() == size;
}

// Makes room for pads the game refuses to open because another pad's entry carries their GUID (see section 7.3.6
// of the protocol notes): each pad in `holders` (device paths) gets a private GUID in the game's books.
// Under a brief suspension of the game, at a moment when no thread is inside the pad manager or holds the lock
// of the device map and the map is consistent, four copies of the GUID are replaced: the key of the pad's map
// entry, the copy in its device record, the GUID of the controller slot the pad is bound to, and that
// controller's GUID in the settings in memory. The new value lies between the neighbouring keys (PrivateKey),
// so the map stays sorted and no pointer changes: the game's polling thread, which walks the map without a
// lock, is not affected wherever it is. A pad that has a private GUID already is left as it is.
// Returns the number of pads renamed; 0 when nothing was done (and nothing written); -1 when a write failed.
// With 0, `busy` says that it was only because the game was in the middle of something every time, and `broken`
// that the game's books are not laid out the way this tool knows them.
int LiveGame::RenameDevices(const std::vector<std::wstring>& holders, bool& busy, bool& broken)
{
    busy = broken = false;
    int unreadable = 0;
    typedef LONG(NTAPI * NtProcessCall)(HANDLE);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtProcessCall suspend = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtSuspendProcess") : nullptr;
    NtProcessCall resume = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtResumeProcess") : nullptr;
    if (!suspend || !resume || holders.empty()) return 0;

    struct Change {
        std::wstring path;
        uint64_t node = 0, record = 0;
        GUID from = {}, to = {};
        int slot = -1;
    };
    std::vector<SlotEntry> table(256);
    std::vector<MapEntry> map;
    std::vector<Change> changes;
    // Nothing in the loop may wait for the game: it is frozen between suspend and resume.
    for (int attempt = 0; attempt < 100; attempt++) {
        if (suspend(process_) < 0) return 0;
        int result = 0;
        busy = false;
        changes.clear();
        uint64_t manager = 0, layer = 0, owner = 0, mapOwner = 0, begin = 0, end = 0;
        SettingsData mem = {};
        if (ReadValue(base_ + kRvaPadManager, manager) && manager && ReadValue(manager + kMgrLockOwner, owner) &&
            ReadValue(base_ + kRvaPadLayer, layer) && layer && ReadValue(layer + kLayerLockOwner, mapOwner) &&
            ReadValue(manager + kMgrSlotsBegin, begin) && ReadValue(manager + kMgrSlotsEnd, end) && SlotTableSane(begin, end)) {
            const size_t count = (size_t)((end - begin) / sizeof(SlotEntry));
            // A thread inside the manager or the map: let it finish, try again. The same for a map that does not
            // read as one although nobody is at it - but only a few times: after that it is not a map being
            // changed, it is something this tool does not know, and the game is not stopped for it over and over.
            const bool locked = owner != 0 || mapOwner != 0;
            const bool readable = !locked && ReadDeviceMap(map);
            if (!locked && !readable && ++unreadable >= 5) broken = true;
            busy = !broken && !readable;
            if (readable && Read(begin, table.data(), count * sizeof(SlotEntry)) && ReadValue(base_ + kRvaSettings, mem)) {
                for (const std::wstring& holder : holders) {
                    for (size_t k = 0; k < map.size(); k++) {
                        MapEntry& e = map[k];
                        uint64_t vtable = 0;
                        GUID own = {};
                        if (!e.record || !ReadValue(e.record, vtable) || vtable != base_ + kRvaPadRecordVtable) continue;
                        if (!ReadValue(e.record + kRecordGuid, own) || !GuidEq(own, e.key)) continue;
                        if (!SamePath(ReadPathAt(e.record + kRecordGuid + kPadPathAfterGuid), holder)) continue;
                        Change c;
                        c.path = holder;
                        c.node = e.node;
                        c.record = e.record;
                        c.from = e.key;
                        if (PrivateGuid(e.key) ||
                            !PrivateKey(e.key, k > 0 ? &map[k - 1].key : nullptr, k + 1 < map.size() ? &map[k + 1].key : nullptr, c.to))
                            break;      // has a private name already, or there is no room for one: leave the pad as it is
                        // The controller the pad is bound to: its pad object points at the record's GUID.
                        for (int slot = 0; slot < 8; slot++) {
                            const int32_t device = table[slot].deviceOfSlot;
                            uint64_t guidAt = 0;
                            if (device >= 0 && (size_t)device < count && table[device].device &&
                                ReadValue(table[device].device + kPadGuidPtr, guidAt) && guidAt == e.record + kRecordGuid)
                                c.slot = slot;
                        }
                        e.key = c.to;       // what the neighbours of a later change have to stay clear of
                        changes.push_back(c);
                        break;
                    }
                }
                bool ok = true;
                for (const Change& c : changes) {
                    ok = ok && Write(c.node + offsetof(MapNode, key), &c.to, sizeof(GUID)) && Write(c.record + kRecordGuid, &c.to, sizeof(GUID));
                    if (c.slot < 0) continue;
                    if (GuidEq(table[c.slot].guid, c.from))
                        ok = ok && Write(begin + (uint64_t)c.slot * sizeof(SlotEntry) + offsetof(SlotEntry, guid), &c.to, sizeof(GUID));
                    if (GuidEq(mem.hid[c.slot + 1].guid, c.from))
                        ok = ok && Write(base_ + kRvaSettings + offsetof(SettingsData, hid) + (uint64_t)(c.slot + 1) * sizeof(HidBlock) +
                            offsetof(HidBlock, guid), &c.to, sizeof(GUID));
                }
                result = !ok ? -1 : (int)changes.size();
            }
        }
        resume(process_);
        for (const Change& c : changes)
            Log(L"游戏里改名%s: %s 的编号 %s -> %s（%s）", result < 0 ? L"（写入失败）" : L"", c.path.c_str(), GuidStr(c.from).c_str(),
                GuidStr(c.to).c_str(), c.slot >= 0 ? Fmt(L"控制器 %d", c.slot + 1).c_str() : L"还没有绑定控制器");
        if (result != 0) return result;
        if (!busy) return 0;
        Sleep(1);
    }
    return 0;
}

LiveGame::ApplyResult LiveGame::Apply(const SettingsData& file, ApplyMode mode, const std::vector<PadDevice>& listed)
{
    ApplyResult r;
    r.state = Open();
    if (r.state != Ready) {
        if (r.state != NotRunning) r.note = std::wstring(L"游戏") + StateText(r.state) + L"。";
        return r;
    }
    SettingsData mem;
    if (!ReadSettings(mem)) {
        r.note = L"读取游戏内存失败，未做热更新。";
        return r;
    }
    if (mem.flags & F_XINPUT) {
        r.xinput = true;
        r.note = L"游戏是以 XInput 模式启动的，新的手柄分配要重启游戏一次才生效。";
        return r;
    }
    if (file.flags & F_XINPUT) {
        r.note = L"设置已改为 XInput 模式，要重启游戏才生效。";
        return r;
    }

    bool unsettled = false;     // something that may be different the next time round
    // A pad that was unplugged since the list was made counts as not connected - which it will be on the list
    // in a moment. Otherwise it would look like a pad the game does not want.
    std::vector<PadDevice> attached = StillThere(listed, unsettled);

    std::vector<GameDevice> game;
    SettingsData want = file;
    // Looks at the game's pads and works out the table for them.
    auto look = [&]() {
        ApplyResult now;
        ReadDevices(game);
        want = Translate(file, attached, game, &now);
        for (int n = 0; n < 8; n++) {
            r.missing[n] = now.missing[n];
            r.translated[n] = now.translated[n];
            r.conflictWith[n] = now.conflictWith[n];
        }
    };
    // Gives the pads at these device paths private GUIDs in the game's books. False when a write failed.
    auto giveNames = [&](const std::vector<std::wstring>& holders, int& renamed) {
        renamed = 0;
        if (holders.empty() || namesFail_) return true;
        bool busy = false, broken = false;
        renamed = RenameDevices(holders, busy, broken);
        if (renamed < 0) {
            r.note = L"写入游戏内存失败：" + WinErr(GetLastError());
            return false;
        }
        if (renamed == 0) {
            if (busy) unsettled = true;     // the game was in the middle of something every time: the next round tries again
            if (broken) {
                // The game's books are not what this tool knows: they are left alone for as long as this game runs.
                namesFail_ = true;
                Log(L"游戏里改名: 做不了（输入层的设备表和预期的不一样），这次游戏运行期间不再尝试");
            }
            return true;
        }
        r.renamed += renamed;
        if (!ReadSettings(mem)) {
            r.note = L"读取游戏内存失败，未做热更新。";
            return false;
        }
        look();
        return true;
    };
    look();

    // First of all, every pad that wants one gets its private GUID (see WantsPrivateName).
    {
        std::vector<std::wstring> holders;
        for (const GameDevice& g : game)
            if (WantsPrivateName(g, attached)) holders.push_back(g.path);
        int renamed = 0;
        if (!giveNames(holders, renamed)) return r;
    }

    // A connected pad the game does not hold. The game opens a pad it is told about only when the GUID that its
    // own DirectInput has for the pad is not in its device map yet - and which GUID that is cannot be told from
    // outside: a DirectInput that has been running for a while keeps the GUID it once gave a device path, so it
    // need not be the one a fresh enumeration shows here. Whichever it is, what can stand in the way is a pad of
    // the same model that the game holds under a real GUID. Every such pad gets a private one in the game's
    // books, then the game is told about the missing pads again. A pad that got in that way holds a real GUID
    // itself and can be in the way of the next one, so this goes round for as long as something comes of it.
    for (int round = 0; round < 4; round++) {
        std::vector<std::wstring> holders;
        bool waiting = false;       // there is a connected pad of the table that the game does not hold
        for (int n = 1; n <= 8; n++) {
            const PadDevice* pad = r.missing[n - 1] ? FindPad(attached, file.hid[n].guid) : nullptr;
            if (!pad) continue;
            waiting = true;
            for (const GameDevice& g : game) {
                if (!g.hasGuid || g.path.empty() || PrivateGuid(g.guid)) continue;
                const PadDevice* holder = nullptr;
                for (const PadDevice& d : attached)
                    if (SamePath(d.path, g.path)) holder = &d;
                if (!holder) {
                    // Unplugged a moment ago: the game drops its entry by itself. Until then it may be in the way.
                    if (Leaving(g, attached)) unsettled = true;
                    continue;
                }
                bool noted = false;
                for (const std::wstring& h : holders) noted = noted || SamePath(h, g.path);
                if (!noted && pad->vid == holder->vid && pad->pid == holder->pid) holders.push_back(g.path);
            }
        }
        if (!waiting) break;
        int renamed = 0;
        if (!giveNames(holders, renamed)) return r;
        // The game was told about these pads a moment ago: telling it again is worth it only when a pad was
        // cleared out of their way since.
        if (round > 0 && renamed == 0) break;
        if (mode != Full) {
            // Before the game is told: bring its table in line as far as the light way goes. An empty controller
            // may still carry a GUID from the time before this tool looked after the table, and a pad that
            // arrives under that GUID would be put there by the game itself, whichever pad it is.
            LightPlan plan;
            const SettingsData light = KeepVacantRules(want, mem);
            if (PlanLight(mem, file, light, attached, game, plan) && !plan.Empty()) {
                const int done = ApplyLight(light, plan);
                if (done < 0) {
                    r.note = L"写入游戏内存失败：" + WinErr(GetLastError());
                    return r;
                }
                if (done > 0) {
                    r.light = true;
                    if (!ReadSettings(mem)) {
                        r.note = L"读取游戏内存失败，未做热更新。";
                        return r;
                    }
                }
            }
        }
        // Tell the game about the pads as Windows does when one is plugged in, and give it a moment to open them.
        for (int n = 1; n <= 8; n++) {
            const PadDevice* pad = r.missing[n - 1] ? FindPad(attached, file.hid[n].guid) : nullptr;
            if (pad && AnnounceDevice(pad->path)) r.announced[n - 1] = true;
        }
        for (int i = 0; i < 20; i++) {
            Sleep(50);
            attached = StillThere(attached, unsettled);     // a pad that was unplugged meanwhile is not waited for
            look();
            bool still = false;
            for (int n = 0; n < 8; n++) still = still || (r.missing[n] && r.announced[n]);
            if (!still) break;
        }
    }
    r.retryLater = unsettled;
    r.want = want;
    unsigned expectBound = 0;
    for (int n = 1; n <= 8; n++)
        if (!GuidIsNull(file.hid[n].guid) && FindPad(attached, file.hid[n].guid) && !r.missing[n - 1]) expectBound |= 1u << (n - 1);

    if (mode != Full) {
        // The light way: write only what differs, and leave every controller alone that has its pad.
        bool changing = false;      // the game's state kept moving under the plan
        // What happens by itself comes round again with the next timer tick; what the user asked for waits here
        // for the game to settle (a pad that was just unplugged is released within a second or two).
        const int attempts = mode == LightOnly ? 3 : 18;
        for (int attempt = 0; attempt < attempts; attempt++) {
            LightPlan plan;
            changing = false;
            const SettingsData light = KeepVacantRules(want, mem);
            if (!PlanLight(mem, file, light, attached, game, plan)) {
                r.whyFull = plan.why;
                if (!plan.changing) break;
                changing = true;
                if (mode == LightOnly) break;
                Sleep(150);
                if (!ReadSettings(mem) || !ReadDevices(game)) break;
                want = Translate(file, attached, game, nullptr);
                r.want = want;
                continue;
            }
            if (plan.Empty()) {
                r.applied = true;
                r.unchanged = !r.light;     // unless the table was brought in line above, before the game was told of a pad
                if (r.light) r.note = L"已应用到游戏，其他手柄不受影响。";
                ReadBound(r.bound);
                return r;
            }
            const int done = ApplyLight(light, plan);
            if (done < 0) {
                r.note = L"写入游戏内存失败：" + WinErr(GetLastError());
                return r;
            }
            if (done > 0) {
                r.light = true;
                // The game attaches a newly bound pad on its next frame.
                uint64_t manager = 0;
                ReadValue(base_ + kRvaPadManager, manager);
                bool attachedAll = false, left = false;
                for (int i = 0; i < 60 && !attachedAll; i++) {
                    attachedAll = true;
                    left = false;
                    for (const LightPlan::Step& s : plan.steps) {
                        ControllerState c;
                        if (s.bindDevice < 0 || (ReadController(manager, s.slot, c) && c.pad)) continue;
                        // Not attached yet - or it never will be, because the pad was unplugged just now.
                        const PadDevice* pad = FindPad(attached, file.hid[s.slot + 1].guid);
                        if (pad && !InterfacePresent(pad->path)) left = true;
                        else attachedAll = false;
                    }
                    if (!attachedAll) Sleep(25);
                }
                ReadBound(r.bound);
                r.applied = attachedAll;
                r.pending = !attachedAll;
                r.retryLater = r.retryLater || left;
                r.note = attachedAll ? L"已应用到游戏，其他手柄不受影响。" : L"已写入游戏内存，游戏回到前台后会自动接上。";
                return r;
            }
            // The game's state changed between looking and writing: look again.
            changing = true;
            Sleep(30);
            if (!ReadSettings(mem) || !ReadDevices(game)) break;
            want = Translate(file, attached, game, nullptr);
            r.want = want;
        }
        if (changing) r.whyFull = L"游戏里的手柄状态正在变化";
        if (mode == LightOnly) {
            ReadBound(r.bound);
            r.retryLater = r.retryLater || changing;
            r.needsFull = !changing;
            r.note = changing ? L"游戏里的手柄状态正在变化，稍后自动重试。"
                              : L"这次改动要让游戏把所有手柄重新接入一次才能生效（" + r.whyFull +
                                    L"）。那样会重置阵营选择、打断比赛，所以没有自动执行；方便的时候点「应用」。";
            return r;
        }
    }

    // The full way: swap the table and make the game forget which device sits where, so that it matches every
    // connected pad again. If the game cannot be paused for that, fall back to swapping the table only;
    // connected pads then keep their old slot until they are re-plugged.
    // A table without any GUID makes the game hand out its devices in order, like after a start with nothing
    // assigned. That is meant for a file without pads - not for a table that is empty only because the GUIDs of
    // its pads are held back until the game has the pads (see Translate).
    bool assigned = false;
    for (int n = 1; n <= 8; n++) assigned = assigned || !GuidIsNull(file.hid[n].guid);
    int reset = ResetBindings(want, assigned || keepEmpty_);
    if (reset < 0) {
        r.note = L"写入游戏内存失败：" + WinErr(GetLastError());
        return r;
    }
    r.rematched = reset > 0;
    if (!r.rematched) {
        if (!Write(base_ + kRvaSettings + offsetof(SettingsData, hid), want.hid, sizeof want.hid) ||
            !Write(base_ + kRvaAppliedMode, &kTrigger, 1)) {
            r.note = L"写入游戏内存失败：" + WinErr(GetLastError());
            return r;
        }
        for (int n = 1; n <= 8; n++) {
            if (GuidEq(mem.hid[n].guid, want.hid[n].guid)) continue;
            const GUID* changed[2] = { &mem.hid[n].guid, &want.hid[n].guid };
            for (const GUID* g : changed) {
                bool noted = false;
                for (const GUID& x : r.rebind) noted = noted || GuidEq(x, *g);
                if (!GuidIsNull(*g) && !noted) r.rebind.push_back(*g);
            }
        }
    }

    bool consumed = false;
    for (int i = 0; i < 75 && !consumed; i++) {
        Sleep(20);
        uint8_t appliedFor = kTrigger;
        if (!ReadValue(base_ + kRvaAppliedMode, appliedFor)) break;
        consumed = appliedFor != kTrigger;
    }
    if (!consumed) {
        r.pending = true;
        r.note = L"已写入游戏内存，游戏回到前台后会自动套用。";
        return r;
    }
    uint64_t manager = 0, begin = 0, end = 0;
    const bool haveTable = ReadValue(base_ + kRvaPadManager, manager) && manager &&
        ReadValue(manager + kMgrSlotsBegin, begin) && ReadValue(manager + kMgrSlotsEnd, end) && SlotTableSane(begin, end);

    // The game needs a few frames to fetch the pads again and bind them. Wait until the controllers that
    // should get a device have one; a pad that was plugged in a moment ago can take a little longer.
    for (int i = 0; haveTable && i < 50; i++) {
        Sleep(30);
        unsigned boundMask = 0;
        for (int n = 1; n <= 8; n++) {
            int32_t device = -1;
            ReadValue(begin + (uint64_t)(n - 1) * sizeof(SlotEntry) + offsetof(SlotEntry, deviceOfSlot), device);
            if (device >= 0) boundMask |= 1u << (n - 1);
        }
        if (i >= 3 && (boundMask & expectBound) == expectBound) break;
    }

    // Check what the game ended up with. It only registers non-empty slots, so without the reset above
    // a slot that was emptied would still hold its old GUID in the pad manager.
    bool verified = false;
    if (haveTable) {
        verified = true;
        for (int n = 1; n <= 8; n++) {
            uint64_t at = begin + (uint64_t)(n - 1) * sizeof(SlotEntry);
            SlotEntry e = {};
            if (!ReadValue(at, e)) {
                verified = false;
                continue;
            }
            r.bound[n - 1] = e.deviceOfSlot >= 0;
            if (GuidIsNull(want.hid[n].guid)) {
                if (!GuidIsNull(e.guid)) {
                    const GUID zero = {};
                    Write(at + offsetof(SlotEntry, guid), &zero, sizeof zero);
                }
            } else if (!GuidEq(e.guid, want.hid[n].guid)) {
                verified = false;
            }
        }
    }
    r.applied = true;
    r.note = verified ? L"已应用到游戏，所有手柄在游戏里重新接入了一次。" : L"游戏已重新套用设置，但槽位表核对不一致，建议在游戏里确认一下。";
    return r;
}

// Under a brief suspension of the game, at a moment when no thread is inside the pad manager:
//   - put the new controller table into the game's settings and into the manager's slot GUIDs,
//   - drop every device from the slot table and clear all device <-> slot bindings,
//   - invalidate the "applied for mode" byte.
// On its next frame the game re-applies the mappings (which detaches every player's pad), fetches the devices
// again and - as when a pad is plugged in - matches each of them against the slot GUIDs.
// keepGuidMode: the game goes on matching pads by GUID even when the table has none at the moment.
// Returns 1 when done, 0 when it could not be done (nothing was written), -1 when a write failed.
int LiveGame::ResetBindings(const SettingsData& file, bool keepGuidMode)
{
    typedef LONG(NTAPI * NtProcessCall)(HANDLE);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NtProcessCall suspend = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtSuspendProcess") : nullptr;
    NtProcessCall resume = ntdll ? (NtProcessCall)GetProcAddress(ntdll, "NtResumeProcess") : nullptr;
    if (!suspend || !resume) return 0;

    bool anyGuid = false;
    for (int n = 1; n <= 8; n++) anyGuid = anyGuid || !GuidIsNull(file.hid[n].guid);

    // Nothing in the loop may throw or block: the game is frozen between suspend and resume.
    std::vector<SlotEntry> table(256);
    for (int attempt = 0; attempt < 100; attempt++) {
        if (suspend(process_) < 0) return 0;
        int result = 0;
        bool busy = false;
        uint64_t manager = 0, owner = 0, begin = 0, end = 0;
        if (ReadValue(base_ + kRvaPadManager, manager) && manager && ReadValue(manager + kMgrLockOwner, owner) &&
            ReadValue(manager + kMgrSlotsBegin, begin) && ReadValue(manager + kMgrSlotsEnd, end) && SlotTableSane(begin, end)) {
            busy = owner != 0;      // a thread is inside the manager: let it finish and try again
            const size_t count = (size_t)((end - begin) / sizeof(SlotEntry));
            if (!busy && Read(begin, table.data(), count * sizeof(SlotEntry))) {
                bool ok = true;
                for (size_t i = 0; i < count; i++) {
                    SlotEntry& e = table[i];
                    if (e.device) {
                        // Give back the reference the table holds. The count is stored as "references - 1";
                        // never take the last one, the object would have to be destroyed.
                        int32_t refs = 0;
                        if (ReadValue(e.device + 8, refs) && refs > 0) {
                            refs--;
                            ok = ok && Write(e.device + 8, &refs, sizeof refs);
                        }
                        e.device = 0;
                    }
                    e.slotOfDevice = -1;
                    e.deviceOfSlot = -1;
                    if (i < 8) e.guid = file.hid[i + 1].guid;
                }
                ok = ok && Write(begin, table.data(), count * sizeof(SlotEntry));
                ok = ok && Write(base_ + kRvaSettings + offsetof(SettingsData, hid), file.hid, sizeof file.hid);
                if (!anyGuid && !keepGuidMode) {
                    // Like a fresh start with nothing assigned: controller n takes the n-th device.
                    const uint8_t off = 0;
                    ok = ok && Write(manager + kMgrGuidMode, &off, 1);
                }
                ok = ok && Write(base_ + kRvaAppliedMode, &kTrigger, 1);
                result = ok ? 1 : -1;
            }
        }
        resume(process_);
        if (result != 0) return result;
        if (!busy) return 0;
        Sleep(1);
    }
    return 0;
}

bool LiveGame::ReadDevices(std::vector<GameDevice>& out)
{
    out.clear();
    if (Open() != Ready) return false;
    uint64_t manager = 0, begin = 0, end = 0;
    if (!ReadValue(base_ + kRvaPadManager, manager) || !manager || !ReadValue(manager + kMgrSlotsBegin, begin) ||
        !ReadValue(manager + kMgrSlotsEnd, end) || !SlotTableSane(begin, end))
        return false;
    const uint64_t count = (end - begin) / sizeof(SlotEntry);
    for (uint64_t i = 0; i < count; i++) {
        SlotEntry e = {};
        if (!ReadValue(begin + i * sizeof e, e)) return false;
        if (!e.device) continue;
        GameDevice d;
        d.index = (int)i;
        d.slot = e.slotOfDevice;
        uint64_t guidAt = 0;
        uint8_t connected = 0;
        // The pad object points at +0x20 to its instance GUID, which is followed (at +0x20 from there) by the
        // device path; a "connected" byte is at +0x78.
        d.hasGuid = ReadValue(e.device + kPadGuidPtr, guidAt) && guidAt && ReadValue(guidAt, d.guid);
        if (d.hasGuid) {
            wchar_t path[MAX_PATH] = L"";
            // The string may end close to the end of a memory block: read as much as there is.
            for (size_t chars = MAX_PATH - 1; chars >= 32; chars /= 2) {
                if (Read(guidAt + kPadPathAfterGuid, path, chars * sizeof(wchar_t))) break;
                path[0] = 0;
            }
            path[MAX_PATH - 1] = 0;
            d.path = path;
        }
        d.connected = ReadValue(e.device + kPadConnected, connected) && connected != 0;
        out.push_back(d);
    }
    return true;
}

bool LiveGame::ReadVibration(Vibration& v) const
{
    uint8_t block[kVibrationBlock];
    if (!base_ || !buildOk_ || !Read(base_ + kRvaVibration, block, sizeof block)) return false;
    for (int c = 0; c < 8; c++) {
        v.off[c] = block[c] != 0;
        v.left[c] = v.right[c] = 0;
        uint64_t begin = 0, end = 0;
        memcpy(&begin, block + kVibrationQueues + c * 0x20, sizeof begin);
        memcpy(&end, block + kVibrationQueues + c * 0x20 + 8, sizeof end);
        // The step at the front of the queue is the one that plays now; an empty queue means silence.
        if (!begin || end <= begin || (end - begin) % kVibrationStep != 0 || end - begin > kVibrationStep * 64) continue;
        float step[3];
        if (!Read(begin, step, sizeof step)) continue;
        // The game moves the queue along while it is read from outside: accept only what can be a step.
        if (!(step[0] >= 0 && step[0] <= 1 && step[1] >= 0 && step[1] <= 1 && step[2] > 0 && step[2] < 10)) continue;
        v.left[c] = step[0];
        v.right[c] = step[1];
    }
    return true;
}

std::wstring LiveGame::Diagnostics(bool deep)
{
    std::wstring out;
    State st = Open();
    out += Fmt(L"游戏状态: %s\r\n", StateText(st));
    if (!process_) return out;
    out += Fmt(L"  pid=%lu  base=0x%llX  可写=%d  版本校验=%d\r\n", pid_, (unsigned long long)base_, (int)writable_, (int)buildOk_);
    if (!base_) return out;

    IMAGE_DOS_HEADER dos = {};
    IMAGE_NT_HEADERS64 nt = {};
    if (ReadValue(base_, dos) && ReadValue(base_ + (uint32_t)dos.e_lfanew, nt))
        out += Fmt(L"  TimeDateStamp=0x%08lX (期望 0x%08lX)  SizeOfImage=0x%lX (期望 0x%lX)\r\n",
            nt.FileHeader.TimeDateStamp, kTimeDateStamp, nt.OptionalHeader.SizeOfImage, kSizeOfImage);
    uint8_t s1[sizeof kSig1] = {}, s2[sizeof kSig2] = {};
    bool r1 = Read(base_ + kRvaSig1, s1, sizeof s1), r2 = Read(base_ + kRvaSig2, s2, sizeof s2);
    out += Fmt(L"  特征1 %s: %s\r\n", r1 && memcmp(s1, kSig1, sizeof s1) == 0 ? L"一致" : L"不一致", HexDump(s1, sizeof s1).c_str());
    out += Fmt(L"  特征2 %s: %s\r\n", r2 && memcmp(s2, kSig2, sizeof s2) == 0 ? L"一致" : L"不一致", HexDump(s2, sizeof s2).c_str());

    SettingsData mem = {};
    if (Read(base_ + kRvaSettings, &mem, sizeof mem)) {
        out += Fmt(L"内存中的设置: magic=0x%08X version=%u flags=0x%X (%s) %ux%u\r\n", mem.magic, mem.version, mem.flags,
            (mem.flags & F_XINPUT) ? L"XInput" : L"DirectInput", mem.width, mem.height);
        for (int n = 1; n <= 8; n++)
            out += Fmt(L"  控制器%d  %s  %s\r\n", n, GuidStr(mem.hid[n].guid).c_str(),
                deep ? HexDump((const uint8_t*)mem.hid[n].rule, 48).c_str() : L"");
    } else {
        out += L"内存中的设置: 读取失败\r\n";
    }

    uint8_t applied = 0, mode = 0;
    uint64_t config = 0, settingsPtr = 0, manager = 0;
    ReadValue(base_ + kRvaAppliedMode, applied);
    ReadValue(base_ + kRvaConfig, config);
    if (config) {
        ReadValue(config + 0xBA, mode);
        ReadValue(config + 0xB0, settingsPtr);
    }
    out += Fmt(L"已套用模式字节=0x%02X  配置对象=0x%llX  当前模式=0x%02X  设置指针=0x%llX (期望 0x%llX)\r\n", applied,
        (unsigned long long)config, mode, (unsigned long long)settingsPtr, (unsigned long long)(base_ + kRvaSettings));

    Vibration vib;
    if (ReadVibration(vib)) {
        std::wstring playing;
        bool off = false;
        for (int c = 0; c < 8; c++) {
            off = off || vib.off[c];
            if (vib.left[c] > 0 || vib.right[c] > 0) playing += Fmt(L" 控制器%d=左%.2f/右%.2f", c + 1, vib.left[c], vib.right[c]);
        }
        out += Fmt(L"震动: 游戏内的手柄振动选项=%s  此刻%s\r\n", off ? L"关" : L"开", playing.empty() ? L" 没有震动" : playing.c_str());
    }

    ReadValue(base_ + kRvaPadManager, manager);
    out += Fmt(L"手柄管理器=0x%llX\r\n", (unsigned long long)manager);
    if (!manager) return out;
    uint64_t vtable = 0, source = 0, begin = 0, end = 0;
    uint8_t guidMode = 0;
    ReadValue(manager, vtable);
    ReadValue(manager + kMgrSource, source);
    ReadValue(manager + kMgrGuidMode, guidMode);
    ReadValue(manager + kMgrSlotsBegin, begin);
    ReadValue(manager + kMgrSlotsEnd, end);
    out += Fmt(L"  vtable=base+0x%llX (期望 0x2AC5B68)  输入源=0x%llX  GUID模式=%u  槽位表=0x%llX..0x%llX\r\n",
        (unsigned long long)(vtable - base_), (unsigned long long)source, (unsigned)guidMode, (unsigned long long)begin, (unsigned long long)end);
    uint64_t lockOwner = 0, playersBegin = 0, playersEnd = 0;
    ReadValue(manager + kMgrLockOwner, lockOwner);
    ReadValue(manager + kMgrPlayersBegin, playersBegin);
    ReadValue(manager + kMgrPlayersEnd, playersEnd);
    out += Fmt(L"  锁持有线程=0x%llX\r\n", (unsigned long long)lockOwner);
    uint64_t players = playersEnd > playersBegin ? (playersEnd - playersBegin) / 0x68 : 0;
    for (uint64_t i = 0; i < players && i < 8; i++) {
        uint64_t p[5] = {};
        int32_t tail[5] = {};
        if (!Read(playersBegin + i * 0x68, p, sizeof p) || !Read(playersBegin + i * 0x68 + 0x48, tail, sizeof tail)) break;
        out += Fmt(L"  控制器%llu: 手柄对象=0x%llX 键盘=0x%llX 鼠标=0x%llX 其他=0x%llX 组合=0x%llX 种类掩码=0x%X 已接设备数=%d\r\n",
            (unsigned long long)(i + 1), (unsigned long long)p[0], (unsigned long long)p[1], (unsigned long long)p[2],
            (unsigned long long)p[3], (unsigned long long)p[4], tail[2], tail[3]);
        ControllerState state;
        if (ReadController(manager, (int)i, state)) {
            const wchar_t* check = L"未核对";
            if (ActionNames()) {
                const std::string expect = PadMapping(mem.hid[i + 1].rule);
                check = state.mapping.compare(0, expect.size(), expect) == 0 ? L"与内存中的设置一致" : L"与内存中的设置不一致";
            }
            out += Fmt(L"      映射串 %llu 字符（容量 %llu），%s\r\n", (unsigned long long)state.mapping.size(),
                (unsigned long long)state.capacity, check);
            if (deep) out += L"      " + std::wstring(state.mapping.begin(), state.mapping.end()) + L"\r\n";
        }
    }
    uint64_t count = (end > begin) ? (end - begin) / sizeof(SlotEntry) : 0;
    if (count == 0 || count > 256) return out;
    out += Fmt(L"  槽位表共 %llu 项:\r\n", (unsigned long long)count);
    for (uint64_t i = 0; i < count; i++) {
        SlotEntry e = {};
        if (!ReadValue(begin + i * sizeof e, e)) break;
        if (!e.device && GuidIsNull(e.guid) && e.slotOfDevice == -1 && e.deviceOfSlot == -1) continue;
        uint64_t devVtable = 0, guidAt = 0;
        GUID devGuid = {};
        uint8_t connected = 0;
        wchar_t devPath[MAX_PATH] = L"";
        if (e.device) {
            ReadValue(e.device, devVtable);
            if (ReadValue(e.device + kPadGuidPtr, guidAt) && guidAt) {
                ReadValue(guidAt, devGuid);
                for (size_t chars = MAX_PATH - 1; chars >= 32; chars /= 2) {
                    if (Read(guidAt + kPadPathAfterGuid, devPath, chars * sizeof(wchar_t))) break;
                    devPath[0] = 0;
                }
                devPath[MAX_PATH - 1] = 0;
            }
            ReadValue(e.device + kPadConnected, connected);
        }
        out += Fmt(L"  [%2llu] 设备=0x%llX vtable=base+0x%llX 设备GUID=%s 已连接=%u  设备所属槽位=%d  槽位绑定设备=%d  槽位GUID=%s\r\n",
            (unsigned long long)i, (unsigned long long)e.device, (unsigned long long)(devVtable ? devVtable - base_ : 0),
            e.device ? GuidStr(devGuid).c_str() : L"-", (unsigned)connected, e.slotOfDevice, e.deviceOfSlot, GuidStr(e.guid).c_str());
        if (e.device) out += Fmt(L"       设备路径=%s\r\n", devPath);
        if (deep && e.device) {
            uint8_t raw[0xC0] = {};
            if (Read(e.device, raw, sizeof raw)) out += L"        " + HexDump(raw, sizeof raw) + L"\r\n";
            uint64_t vt[8] = {};
            if (devVtable && Read(devVtable, vt, sizeof vt)) {
                out += L"        vtbl:";
                for (uint64_t f : vt) out += Fmt(L" +0x%llX", (unsigned long long)(f - base_));
                out += L"\r\n";
            }
        }
    }

    // The DirectInput layer's own list of opened devices: what decides whether a newly arrived pad is opened.
    std::vector<MapEntry> map;
    if (!ReadDeviceMap(map)) {
        out += L"  输入层的设备表: 读不到，或者游戏正在改它\r\n";
        return out;
    }
    int renamed = 0;
    for (const MapEntry& e : map)
        if (PrivateGuid(e.key)) renamed++;
    out += Fmt(L"  输入层的设备表共 %d 项，其中 %d 项是本工具改过名的:\r\n", (int)map.size(), renamed);
    for (const MapEntry& e : map) {
        uint64_t recordVtable = 0;
        ReadValue(e.record, recordVtable);
        const bool pad = recordVtable == base_ + kRvaPadRecordVtable;
        const bool mine = PrivateGuid(e.key);
        if (!deep && !pad) continue;        // keyboard and mouse
        out += Fmt(L"    %s%s  %s\r\n", GuidStr(e.key).c_str(), mine ? L"（改过名）" : L"",
            pad ? ReadPathAt(e.record + kRecordGuid + kPadPathAfterGuid).c_str() : L"(键盘或鼠标)");
    }
    return out;
}
