#include "unlock.h"

namespace unlock {
namespace {

// ---- where things are (RVAs, offsets); doc/settings-protocol.md 7.14 and 7.15
const uint64_t kRvaHidMan = 0x37F0A58, kVtHidMan = 0x2AC5B68;   // the manager of the input devices
const uint64_t kRvaFrame = 0x37F0A48;                           // counts that manager's updates
const uint64_t kRvaWindows = 0x36F9C10, kVtWindows = 0x27C1568; // the manager of the menus' windows
const uint64_t kVtFooter = 0x2BD8A08;       // match2D::Screen::Footer: always with controller 8 in a match, no menu
const uint64_t kRvaMatch = 0x36F3DC8;
const uint64_t kRvaPause = 0x37F47F0, kVtPause = 0x2B3C170;     // common::PauseIO, there only while a match is paused
const uint64_t kVtGamePad = 0x2AC58A0;      // what menus and the match read, one per controller
const uint64_t kVtComposite = 0x2AC7788;    // a pad that puts several pads together
const uint64_t kVtSingle = 0x2AC7660;       // the pad of one device
// In the input manager:
const uint64_t kLock = 0x18, kLockOwner = 0x20;     // its critical section: LockCount (-1 = free), OwningThread
const uint64_t kUsers = 0x48, kRecords = 0x90;      // vectors: game pads by controller; records by controller
const uint64_t kMergedGame = 0xB0, kMerged = 0xB8;  // the merged pad as a game pad, and what it takes its input from
const uint64_t kMask = 0xC0, kMaskBuilt = 0xC4, kMaskRead = 0xC8, kRebuild = 0xCC;
const uint64_t kManSize = 0xD0;
const uint64_t kRecSize = 0x68, kRecComposite = 0x20, kRecCount = 0x54, kRecRenew = 0x58;
const uint64_t kRefs = 0x08;                // in every one of these objects: how many owners it has besides the first
const uint64_t kPadHid = 0x18;              // in a game pad: the pad it takes its input from
const uint64_t kSources = 0x80;             // in a composite: vector of the pads it puts together
const uint64_t kBits = 0x30;                // in a pad: pointer to the buttons that are held (46 bits)
const int kControllers = 8;
// In the window manager: a vector of windows for each controller, and the window of each that takes the input.
const uint64_t kWinLists = 0x08, kWinList = 0x18, kWinEntry = 0x10, kWinFocus = 0xC8, kWinSize = 0x148;
const uint64_t kVtSide = 0x2715608;         // menu::SideSelectEach: a controller's window in the side selection
const uint64_t kVtTitle = 0x2668880;        // menu::TitleStart: the title screen, "press any button"
const uint64_t kVtTeam = 0x271C8C8;         // menu::TeamSelectCommon: the window in which a side chooses its team
// The windows in which a side sets up its game plan. The one it starts with is matchPlan::MainMenu (exe+0x261A968);
// what that opens - the tactics, the lists of players, the boxes that ask - are windows of their own that take its
// place in the controller's list (matchPlan::TacticsPlan seen there, 2026-12-30). They are the 55 window classes
// of namespace matchPlan, and their vtables stand in one block of the exe with nothing else in between (every
// vtable from the first to the last named by its RTTI in the running game, 2026-12-30): matchPlan::Manager's is
// the first, matchPlan::TacticsTeamTacticsDescription's the last.
const uint64_t kVtPlanFirst = 0x26182F8, kVtPlanLast = 0x262F288;
const uint8_t kTeam = 1, kPlan = 2;         // (which of the two a side's window is)
const uint64_t kRvaGlobal = 0x3705E10, kGlobalSystem = 0x50;    // the way to the system data (as in live.cpp) ...
const uint64_t kSysSides = 0x3F308 + 0x2D;  // ... and in it the side of each controller, as last confirmed
const uint8_t kHome = 1, kAway = 2;         // (0: on neither)
const uint64_t kWinContext = 0x88, kWinHasPad = 0x90;   // in a window: its context; in that kind of window: the
                                                        // controller has a pad, then: it is the selection before a match
const uint64_t kCtxUser = 0x114, kCtxActions = 0x120;   // in the context: the controller; how each action is taken:
const int kActions = 12, kConfirm = 0, kBack = 1;       // ... 0 not at all, 1 pressed or held on, 2 pressed, 3 held
const int32_t kOff = 0, kPressed = 2;
const uint64_t kPauseButton = 1ull << 27;               // among the buttons of a pad
const uint64_t kRvaOnline = 0x34A2D40, kVtOffline = 0x2644638;      // how a match is played: this one is offline
// The match keeps what it knows in blocks with two copies, behind references:
const uint64_t kMatchInfo = 0x258, kVtInfo = 0x25969B8, kVtInfoShared = 0x2596918;
const uint64_t kMatchCursors = 0x168, kVtCursors = 0x2597558, kVtCursorsShared = 0x25974B8;
const uint64_t kRefShared = 0x10, kSharedBlock = 0x10;  // in a reference: what all of them share; in that: the block
const uint64_t kInfoRead = 0x8, kInfoWritten = 0x2380;  // MatchInfo: the copy that is read, the one that is written
const uint64_t kInfoAsked = 0x17AA;                     // 1 = a pause is asked for (the game sets it back itself)
const uint64_t kInfoAllowed[2] = { 0x2370, 0x177C };    // the pause button counts only while both are 1
const uint64_t kCursorsRead = 0x4;                      // CursorInfo (who plays): the copy that is read
const int kCursors = 24;
const uint64_t kCursorSize = 0x74, kCursorSide = 0x0, kCursorUser = 0x10, kCursorsPaused = 0x1080;
const uint8_t kNeither = 1;                             // a cursor's side: 0 home, 2 away, 1 neither
const uint64_t kRvaScene = 0x36F3FB8, kScenePads = 0x168;       // the way to the match's own record of the buttons
const uint64_t kMatchPads = 0x8BF0, kVtPads = 0x2599A88, kVtPadsShared = 0x2598BD8;
const uint64_t kPadsRead = 0x4, kPadRead = 0xBBE0;      // in its block: by controller, 1 = the match reads this pad
// The teams of a match, for the commands of a whole team (TeamCommands):
const uint64_t kMatchTeams[2] = { 0x1910, 0x1938 };     // the references to the two teams' TeamAIInfo, home first,
const uint64_t kVtTeams = 0x2596CD8, kVtTeamsShared = 0x2596C38;
const uint64_t kTeamRead = 0x4, kTeamWritten = 0xC148;  // its two copies (0xC144 bytes each);
const uint64_t kTeamLevel = 0xB8A4, kTeamLevelAt = 0xB8C0;      // in a copy: the attack/defence level, 0..4, and
                                                        // the match's clock when it was last set,
const uint64_t kTeamTactics = 0x8E08;                   // and the tactics: first the number of the preset in use, 0..2,
const uint64_t kTacSlots = 0xEF8, kTacSlot = 0x70;      // then the four instructions of each preset (exe+0x8C6430) -
const uint64_t kSlotOn = 0x30;                          // which one it is (first; up to 17) and whether it is on;
const uint64_t kTacAuto = 0x1466;                       // not 0: the game sets the level itself
const uint64_t kInfoClock = 0x1198;                     // MatchInfo: the match's clock, a tick a frame
const uint64_t kCursorsBytes = 0x114C;                  // one copy of CursorInfo: the 24 cursors and, near its end,
const uint64_t kCursorKinds = 0x10E8;                   // a number for each of them (4: its grade is in the cursor)
const uint64_t kCursorFixed = 0x6, kCursorOut = 0xD, kCursorPlayer = 0x20, kCursorGrade = 0x68;
const int kPlayers = 22;                                // the player a cursor holds: 0..10 home, 11..21 away
const uint64_t kRvaRate = 0x351AE54;                    // (float) the frames of a second, as the match counts them,
const uint64_t kRvaSetup = 0x3704E38, kSetupRate = 0x9C, kSetupMode = 0xF0;    // the same as a number, and the mode
const uint64_t kRvaModes = 0x34FC9C0;                   // by mode, 16 bytes each: its kind
const int kModes = 0x3D, kNoCommands = 10;              // ... in that kind no team takes commands (exe+0xA55CF0)
const uint64_t kUp = 1ull << 12, kDown = 1ull << 13, kLeft = 1ull << 14, kRight = 1ull << 15;   // among the buttons
const uint64_t kL2 = 1ull << 4, kL1 = 1ull << 6;        // of a pad (the numbers of the key table's slots)

const wchar_t kNoMenu[] = L"没有菜单";

enum HidKind { NoPad, Composite, Single };

template <class T> T At(const uint8_t* block, uint64_t offset)
{
    T v;
    memcpy(&v, block + offset, sizeof v);
    return v;
}

// The game's memory. What cannot be read comes back as 0 from the short forms; where that would make a
// difference, Get is asked.
struct Mem {
    Io& io;
    explicit Mem(Io& i) : io(i) {}
    bool Read(uint64_t at, void* buf, size_t size) const { return at != 0 && io.Read(at, buf, size); }
    template <class T> bool Get(uint64_t at, T& v) const { return Read(at, &v, sizeof v); }
    uint64_t U64(uint64_t at) const
    {
        uint64_t v = 0;
        return Get(at, v) ? v : 0;
    }
    uint32_t U32(uint64_t at) const
    {
        uint32_t v = 0;
        return Get(at, v) ? v : 0;
    }
    template <class T> void Put(uint64_t at, T v) const
    {
        if (!io.Write(at, &v, sizeof v)) throw Failed{ Fmt(L"0x%llX 写不进去", (unsigned long long)at) };
    }
};

// The game held still.
struct Frozen {
    Io& io;
    explicit Frozen(Io& i) : io(i)
    {
        if (!io.Freeze()) throw Failed{ L"停不住游戏" };
    }
    ~Frozen() { io.Thaw(); }
};

// Where a std::vector of the game begins and how many elements it has, from its three pointers.
void Vector(const uint64_t v[3], uint64_t at, uint64_t size, uint64_t most, uint64_t& begin, uint64_t& count)
{
    if (!(v[0] <= v[1] && v[1] <= v[2]) || (v[1] - v[0]) % size || (v[1] - v[0]) / size > most || (v[1] > v[0] && !v[0]))
        throw Odd{ Fmt(L"0x%llX 处的列表不对", (unsigned long long)at) };
    begin = v[0];
    count = (v[1] - v[0]) / size;
}

void Vector(const Mem& m, uint64_t at, uint64_t size, uint64_t most, uint64_t& begin, uint64_t& count)
{
    uint64_t v[3];
    if (!m.Read(at, v, sizeof v)) throw Odd{ Fmt(L"0x%llX 处的列表读不到", (unsigned long long)at) };
    Vector(v, at, size, most, begin, count);
}

HidKind KindOf(const Mem& m, uint64_t pad)
{
    uint64_t vtable = 0;
    if (!pad || !m.Get(pad, vtable)) return NoPad;
    return vtable == m.io.base + kVtComposite ? Composite : vtable == m.io.base + kVtSingle ? Single : NoPad;
}

// The pads a composite puts together.
std::vector<uint64_t> Sources(const Mem& m, uint64_t composite)
{
    uint64_t begin = 0, count = 0;
    Vector(m, composite + kSources, 8, 64, begin, count);
    std::vector<uint64_t> out((size_t)count);
    for (size_t i = 0; i < out.size(); i++) out[i] = m.U64(begin + 8 * i);
    return out;
}

// A controller's window in the side selection.
struct Side {
    bool there = false;
    uint64_t window = 0, context = 0;
    int32_t actions[kActions] = {};
    bool hasPad = false;
    int before = -1;            // 1: the selection before a match, 0: that of a pause; -1: could not be read
};

// Everything this goes by, read once.
struct Look {
    uint64_t man = 0;
    bool locked = true;                     // somebody is inside the input manager
    uint64_t users[kControllers] = {};      // the game pads
    uint64_t pads[kControllers] = {};       // the pad of each controller, as the game chooses it
    uint64_t inputs[kControllers] = {};     // where each controller takes its input from right now
    int32_t renew[kControllers] = {};
    std::vector<int> on;                    // the controllers that take it from somewhere else
    uint64_t mergedGame = 0, merged = 0;
    uint32_t mask = 0, built = 0, read = 0;
    int32_t rebuild = 0;
    uint32_t frame = 0;
    bool steady = false;                    // the game has built the merged pad for the mask and is done with it
    std::vector<uint64_t> windows[kControllers];
    uint64_t focus[kControllers] = {};
    bool title = false;                     // the window of controller 1 that takes the input is the title screen
    uint8_t ofSide[kControllers] = {};      // the controller has a window that is its side's: kTeam, kPlan; 0 none
    uint8_t side[kControllers] = {};        // which side each controller is on (kHome, kAway); 0 also when not looked at
    uint64_t match = 0, pause = 0;
    int32_t pauser = -1, pauseKind = -1;
    Side sides[kControllers];
};

Side SideWindow(const Mem& m, uint64_t window, int who)
{
    Side side;
    side.there = true;
    side.window = window;
    side.context = m.U64(window + kWinContext);
    int32_t user = -1;
    bool fine = side.context && m.Read(side.context + kCtxActions, side.actions, sizeof side.actions) && m.Get(side.context + kCtxUser, user) &&
                user == who;
    for (int32_t a : side.actions) fine = fine && a >= 0 && a <= 3;
    if (!fine) throw Odd{ Fmt(L"控制器 %d 的选边窗口不是预期的样子", who + 1) };
    uint8_t flags[2] = {};
    if (m.Read(window + kWinHasPad, flags, sizeof flags)) {
        side.hasPad = flags[0] != 0;
        side.before = flags[1];
    }
    return side;
}

// Throws Odd when something is not what it should be.
Look LookAt(const Mem& m)
{
    Look s;
    const uint64_t base = m.io.base;
    uint8_t man[kManSize];
    s.man = m.U64(base + kRvaHidMan);
    if (!s.man || !m.Read(s.man, man, sizeof man) || At<uint64_t>(man, 0) != base + kVtHidMan) throw Odd{ L"输入管理器读不到，或者不是预期的样子" };
    s.locked = At<int32_t>(man, kLock) != -1 || At<uint64_t>(man, kLockOwner) != 0;

    uint64_t begin = 0, count = 0, three[3];
    memcpy(three, man + kUsers, sizeof three);
    Vector(three, s.man + kUsers, 8, 64, begin, count);
    if (count < kControllers) throw Odd{ Fmt(L"输入管理器里的控制器只有 %d 个", (int)count) };
    if (!m.Read(begin, s.users, sizeof s.users)) throw Odd{ L"输入管理器里的控制器读不到" };
    memcpy(three, man + kRecords, sizeof three);
    Vector(three, s.man + kRecords, kRecSize, 64, begin, count);
    if (count < kControllers) throw Odd{ Fmt(L"输入管理器里的记录只有 %d 条", (int)count) };
    uint8_t records[kControllers * kRecSize];
    if (!m.Read(begin, records, sizeof records)) throw Odd{ L"输入管理器里的记录读不到" };
    // The pad of each controller, chosen as the game does it (exe+0x1B53FD0): the composite when there is one
    // and something is in it, else the single one.
    for (int i = 0; i < kControllers; i++) {
        const uint8_t* r = records + kRecSize * i;
        const uint64_t composite = At<uint64_t>(r, kRecComposite), single = At<uint64_t>(r, 0);
        const uint64_t pad = composite && At<int32_t>(r, kRecCount) ? composite : single;
        if (pad && KindOf(m, pad) == NoPad) throw Odd{ Fmt(L"控制器 %d 的手柄对象不是预期的样子", i + 1) };
        s.pads[i] = pad;
        s.renew[i] = At<int32_t>(r, kRecRenew);
    }
    // Where each takes its input from right now. By itself that is its own pad; a controller has no game pad
    // without any input, and for a frame while the game makes the object anew.
    for (int i = 0; i < kControllers; i++) {
        s.inputs[i] = s.pads[i];
        if (!s.users[i]) continue;
        uint64_t head[4];
        if (!m.Read(s.users[i], head, sizeof head) || head[0] != base + kVtGamePad) throw Odd{ Fmt(L"控制器 %d 的输入对象不是预期的样子", i + 1) };
        s.inputs[i] = head[kPadHid / 8];
        if (KindOf(m, s.inputs[i]) == NoPad) throw Odd{ Fmt(L"控制器 %d 的输入来源不是预期的样子", i + 1) };
    }
    for (int i = 0; i < kControllers; i++)
        if (s.users[i] && s.pads[i] && s.inputs[i] != s.pads[i]) s.on.push_back(i);
    s.mergedGame = At<uint64_t>(man, kMergedGame);
    s.merged = At<uint64_t>(man, kMerged);
    s.mask = At<uint32_t>(man, kMask);
    s.built = At<uint32_t>(man, kMaskBuilt);
    s.read = At<uint32_t>(man, kMaskRead);
    s.rebuild = At<int32_t>(man, kRebuild);
    s.frame = m.U32(base + kRvaFrame);
    s.steady = s.merged && s.mergedGame && s.mask == s.built && s.built == s.read && !s.rebuild && m.U64(s.mergedGame + kPadHid) == s.merged &&
               KindOf(m, s.merged) == Composite;

    // the menus
    const uint64_t wm = m.U64(base + kRvaWindows);
    uint8_t lists[kWinSize];
    if (!wm || !m.Read(wm, lists, sizeof lists) || At<uint64_t>(lists, 0) != base + kVtWindows) throw Odd{ L"菜单管理器读不到，或者不是预期的样子" };
    for (int i = 0; i < kControllers; i++) {
        memcpy(three, lists + kWinLists + kWinList * i, sizeof three);
        Vector(three, wm + kWinLists + kWinList * i, kWinEntry, 64, begin, count);
        std::vector<uint64_t> entries((size_t)count * 2, 0);
        if (count) m.Read(begin, entries.data(), entries.size() * 8);       // what cannot be read counts as a window all the same
        for (size_t k = 0; k < (size_t)count; k++) {
            const uint64_t window = entries[2 * k], vtable = window ? m.U64(window) : 0;
            if (window && vtable == base + kVtFooter) continue;
            s.windows[i].push_back(window);
            if (window && vtable == base + kVtSide) s.sides[i] = SideWindow(m, window, i);
            if (window && vtable == base + kVtTeam) s.ofSide[i] = kTeam;
            if (window && vtable >= base + kVtPlanFirst && vtable <= base + kVtPlanLast) s.ofSide[i] = kPlan;
        }
        const uint64_t focus = At<uint64_t>(lists, kWinFocus + 16 * i);
        s.focus[i] = focus && m.U64(focus) == base + kVtFooter ? 0 : focus;
    }
    s.title = s.focus[0] && m.U64(s.focus[0]) == base + kVtTitle;
    // Who is on which side matters where a side has a window of its own: looked at when one is up.
    bool sides = false;
    for (uint8_t kind : s.ofSide) sides = sides || kind;
    if (sides) {
        const uint64_t global = m.U64(base + kRvaGlobal), sys = global ? m.U64(global + kGlobalSystem) : 0;
        uint8_t side[kControllers];
        bool sane = sys && m.Read(sys + kSysSides, side, sizeof side);
        for (uint8_t v : side) sane = sane && v <= kAway;
        if (sane) memcpy(s.side, side, sizeof side);
    }
    s.match = m.U64(base + kRvaMatch);
    s.pause = m.U64(base + kRvaPause);
    if (s.pause) {
        uint8_t record[0x18];
        if (!m.Read(s.pause, record, sizeof record) || At<uint64_t>(record, 0) != base + kVtPause) throw Odd{ L"暂停记录不是预期的样子" };
        s.pauser = At<int32_t>(record, 0x10);
        s.pauseKind = At<int32_t>(record, 0x14);
    }
    return s;
}

Look LookTwice(const Mem& m)
{
    for (int attempt = 0;; attempt++) {
        try {
            return LookAt(m);
        } catch (const Odd&) {
            if (attempt >= 11 || m.io.Gone()) throw;
        }
        m.io.Nap();
    }
}

// The controller that is in charge of the side selection of a paused match, as the game settles it
// (exe+0xC68130). In an ordinary pause that is who paused. When a pad in use is missing while the match runs, the
// game pauses by itself - a pause of kind 2, in the name of the controller without its pad - and opens the side
// selection at once: there it is the controller of the mask's lowest bit, controller 1.
int InChargeOfPause(const Look& s)
{
    if (s.pauseKind != 2) return s.pauser;
    for (int i = 0; i < 32; i++)
        if (s.mask >> i & 1) return i;
    return 0;
}

// What is to be switched on in the side selection: (controller, action) for every controller with a pad that may
// not confirm or go back while the one in charge may: in a pause that is one of the two above (there is nothing
// to confirm then), before a match controller 1. What that one may not do is left alone: then the game does not
// want it.
std::vector<std::pair<int, int>> LockedOut(const Look& s)
{
    std::vector<std::pair<int, int>> out;
    int who = -1, before = 0;
    if (s.pause) {
        who = s.pauseKind == 0 || s.pauseKind == 2 ? InChargeOfPause(s) : -1;
    } else if (!s.match) {
        who = 0;
        before = 1;
    } else {
        return out;
    }
    if (who < 0 || who >= kControllers || !s.sides[who].there) return out;
    for (const Side& side : s.sides)
        if (side.there && side.before != before) return out;
    for (int action : { kConfirm, kBack }) {
        if (s.sides[who].actions[action] != kPressed) continue;
        for (int i = 0; i < kControllers; i++)
            if (s.sides[i].there && s.sides[i].hasPad && s.users[i] && s.sides[i].actions[action] == kOff) out.push_back({ i, action });
    }
    return out;
}

// What the pause button goes by in a match.
struct Play {
    uint64_t flags[2] = {};     // where "a pause is asked for" is: the copy that is written, the one that is read
    bool asked = false, allowed = false;
    uint32_t read = 0;          // the controllers whose pad the match reads, as bits
    uint32_t playing = 0;       // ... and those of them that are on a side: the game pauses for these itself
};

// False when there is no match, when it is an online one, or while the game is just making or clearing these.
bool LookPlay(const Mem& m, const Look& s, Play& p)
{
    const uint64_t base = m.io.base;
    const uint64_t online = m.U64(base + kRvaOnline), scene = m.U64(base + kRvaScene);
    if (!s.match || !scene || !online || m.U64(online) != base + kVtOffline) return false;
    const struct {
        uint64_t owner, at, vtable, vtableShared;
    } refs[3] = {
        { s.match, kMatchInfo, kVtInfo, kVtInfoShared },
        { s.match, kMatchCursors, kVtCursors, kVtCursorsShared },
        { m.U64(scene + kScenePads), kMatchPads, kVtPads, kVtPadsShared },
    };
    uint64_t blocks[3] = {};
    for (int k = 0; k < 3; k++) {
        const uint64_t shared = refs[k].owner ? m.U64(refs[k].owner + refs[k].at + kRefShared) : 0;
        if (!shared || m.U64(refs[k].owner + refs[k].at) != base + refs[k].vtable || m.U64(shared) != base + refs[k].vtableShared) return false;
        blocks[k] = m.U64(shared + kSharedBlock);
        if (!blocks[k]) return false;
    }
    const uint64_t info = blocks[0], cursors = blocks[1], pads = blocks[2];
    p = Play();
    p.flags[0] = info + kInfoWritten + kInfoAsked;
    p.flags[1] = info + kInfoRead + kInfoAsked;
    uint8_t asked[2], allowed[2], paused = 0, read[kControllers], placed[kCursors * kCursorSize];
    if (!m.Get(p.flags[0], asked[0]) || !m.Get(p.flags[1], asked[1]) || !m.Get(info + kInfoRead + kInfoAllowed[0], allowed[0]) ||
        !m.Get(info + kInfoRead + kInfoAllowed[1], allowed[1]) || !m.Get(cursors + kCursorsRead + kCursorsPaused, paused) ||
        !m.Read(cursors + kCursorsRead, placed, sizeof placed) || !m.Read(pads + kPadsRead + kPadRead, read, sizeof read))
        return false;
    bool plain = asked[0] <= 1 && asked[1] <= 1 && allowed[0] <= 1 && allowed[1] <= 1 && paused <= 1;
    for (uint8_t r : read) plain = plain && r <= 1;
    if (!plain) return false;
    p.asked = asked[0] || asked[1];
    p.allowed = allowed[0] && allowed[1] && !paused && !s.pause;
    for (int i = 0; i < kControllers; i++)
        if (read[i]) p.read |= 1u << i;
    for (int i = 0; i < kCursors; i++) {
        const uint8_t* cursor = placed + kCursorSize * i;
        const int32_t user = At<int32_t>(cursor, kCursorUser);
        if (user >= 0 && user < kControllers && (p.read >> user & 1) && cursor[kCursorSide] != kNeither) p.playing |= 1u << user;
    }
    return true;
}

// What the teams of a match take their commands from, and where their data is.
struct Teams {
    uint64_t data[2] = {};              // each team's block, home first
    int32_t clock = 0;                  // the match's clock
    int32_t window = 0;                 // how many ticks two presses may be apart to count as a double press
    uint32_t read = 0;                  // the controllers whose pad the match reads, as bits
    int commander[2] = { -1, -1 };      // the cursor a team takes its commands from; -1: nobody's, or not known
    int cursor[kControllers];           // each controller's cursor, -1: none
    int team[kControllers];             // ... and the team it is on: 0 home, 1 away
    int user[kCursors];                 // each cursor's controller, -1: none
};

// The game's own rule for whose command a team takes (exe+0x4F8350, exe+0x4FD4B0): that of the first cursor that
// holds a player of the team (exe+0xA67010). That is how it goes as long as the team has an ordinary cursor with
// a player at all (exe+0xA55D40) and the mode takes commands (exe+0xA55CF0); where it goes by cursors that are
// fixed to one player instead (exe+0xA66F50), no commander is named here and the team is left alone.
// False as LookPlay, or when something is not the way it was found.
bool LookTeams(const Mem& m, const Look& s, Teams& t)
{
    Play p;
    if (!LookPlay(m, s, p)) return false;
    const uint64_t base = m.io.base;
    t = Teams();
    t.read = p.read;
    for (int k = 0; k < 2; k++) {
        const uint64_t shared = m.U64(s.match + kMatchTeams[k] + kRefShared);
        if (!shared || m.U64(s.match + kMatchTeams[k]) != base + kVtTeams || m.U64(shared) != base + kVtTeamsShared) return false;
        t.data[k] = m.U64(shared + kSharedBlock);
        if (!t.data[k]) return false;
    }
    // (LookPlay has just made sure of these two)
    const uint64_t info = m.U64(m.U64(s.match + kMatchInfo + kRefShared) + kSharedBlock);
    const uint64_t cursors = m.U64(m.U64(s.match + kMatchCursors + kRefShared) + kSharedBlock);
    const uint64_t setup = m.U64(base + kRvaSetup);
    uint8_t placed[kCursorsBytes];
    float rate = 0;
    int32_t ticks = 0, mode = 0, kind = 0;
    if (!info || !cursors || !setup || !m.Get(info + kInfoRead + kInfoClock, t.clock) || !m.Read(cursors + kCursorsRead, placed, sizeof placed) ||
        !m.Get(base + kRvaRate, rate) || !m.Get(setup + kSetupRate, ticks) || !m.Get(setup + kSetupMode, mode) ||
        !m.Get(base + kRvaModes + 16 * (uint64_t)(mode >= 0 && mode < kModes ? mode : 0), kind))
        return false;
    if (!(rate >= 10 && rate <= 1000) || ticks < 10 || ticks > 1000) return false;
    t.window = (int32_t)((float)(uint32_t)(rate * 0.25f + 0.5f) * ((float)ticks / rate));     // a quarter of a second (exe+0x8B9030)
    for (int i = 0; i < kControllers; i++) t.cursor[i] = t.team[i] = -1;
    bool ordinary[2] = {};
    for (int i = 0; i < kCursors; i++) {
        const uint8_t* c = placed + kCursorSize * i;
        const int32_t user = At<int32_t>(c, kCursorUser), number = At<int32_t>(placed, kCursorKinds + 4 * i);
        const uint32_t player = At<uint32_t>(c, kCursorPlayer);
        const int32_t grade = number == 4 ? c[kCursorGrade] : number;
        const bool plain = !c[kCursorFixed] && !c[kCursorOut];
        t.user[i] = user >= 0 && user < kControllers ? user : -1;
        if (player < (uint32_t)kPlayers) {
            const int of = player >= (uint32_t)kPlayers / 2 ? 1 : 0;
            if (t.commander[of] < 0) t.commander[of] = i;
            ordinary[of] = ordinary[of] || (plain && grade <= 3);
        }
        if (t.user[i] >= 0 && t.cursor[t.user[i]] < 0 && plain && (c[kCursorSide] == 0 || c[kCursorSide] == 2)) {
            t.cursor[t.user[i]] = i;
            t.team[t.user[i]] = c[kCursorSide] == 0 ? 0 : 1;
        }
    }
    for (int k = 0; k < 2; k++)
        if (!ordinary[k] || kind == kNoCommands) t.commander[k] = -1;
    return true;
}

std::wstring NamesOf(const std::vector<int>& controllers)
{
    std::wstring out = L"控制器 ";
    for (size_t i = 0; i < controllers.size(); i++) out += (i ? L"、" : L"") + Fmt(L"%d", controllers[i] + 1);
    return out;
}

std::wstring NamesOf(uint32_t mask)
{
    std::vector<int> controllers;
    for (int i = 0; i < kControllers; i++)
        if (mask >> i & 1) controllers.push_back(i);
    return NamesOf(controllers);
}

// The controllers that have a menu window.
std::vector<int> Holders(const Look& s)
{
    std::vector<int> out;
    for (int i = 0; i < kControllers; i++)
        if (!s.windows[i].empty() || s.focus[i]) out.push_back(i);
    return out;
}

// Empty when the menu on the screen belongs to one controller alone; else what speaks against it.
std::wstring WhyNot(const Look& s)
{
    if (s.match && !s.pause) return L"正在比赛";
    const std::vector<int> have = Holders(s);
    if (have.size() > 1) return NamesOf(have) + L" 各有自己的菜单";
    if (have.empty() || !s.focus[have[0]] || s.windows[have[0]].empty()) return kNoMenu;
    if (!s.users[have[0]] || !s.pads[have[0]]) return NamesOf(have) + L" 现在没有输入";
    if (!s.match && have[0] != 0) return Fmt(L"这是控制器 %d 自己的菜单", have[0] + 1);     // e.g. it is that player's turn to choose a team
    // A pause with its menu in front: an ordinary one (kind 0), or one whose side selection has been left (kind
    // 2). The game pauses that way by itself when a pad in use is missing - which is also what it makes of all
    // pads being taken in anew during a match - and the record keeps the kind while the pause menu is up behind
    // the side selection. With "kind 0 only" every other pad was locked out of that menu (seen in the running
    // game, 2026-12-24). The game plan (1) and the kinds nobody has looked at are left alone.
    if (s.match && s.pauseKind != 0 && s.pauseKind != 2) return Fmt(L"不是普通的暂停（方式 %d）", s.pauseKind);
    if (s.match && s.sides[have[0]].there) return L"选边界面开着";
    // Whose the pause menu is: the game builds it for the controller of its mask's lowest bit - controller 1 -
    // and hands it on to whoever paused only when that controller has a pad at that moment (exe+0x4DAA40). It
    // builds the menu anew every time the side selection is left. So after the pad of whoever paused was moved to
    // another controller with the side selection open, the menu is controller 1's while the record goes on naming
    // the other one - and stays that way, also when the pad is moved back (seen in the running game, 2026-12-24
    // and 2026-12-28: every pad but controller 1's was locked out). Any other pair is not the game's doing.
    if (s.match && s.pauser != have[0] && have[0] != 0)
        return Fmt(L"暂停的是控制器 %d，菜单却在%s", s.pauser + 1, NamesOf(have).c_str());
    return L"";
}

// Empty as long as it may stay on for this controller. Between two screens of the menus before a match nobody
// has a window for a moment: that is no reason to stop. In a match it is one: the match may go on the next
// moment, and then the others' pads must not reach that player.
std::wstring WhyStop(const Look& s, int who)
{
    const std::wstring reason = WhyNot(s);
    if (reason == kNoMenu && !s.match) return s.users[who] && s.pads[who] ? L"" : NamesOf(std::vector<int>{ who }) + L" 现在没有输入";
    const std::vector<int> have = Holders(s);
    if (reason.empty() && have != std::vector<int>{ who }) return L"菜单换到了" + NamesOf(have);
    return reason == kNoMenu ? L"暂停菜单没有了" : reason;
}

// Controller 1 and every other one that has a pad which is really there.
uint32_t WantedMask(const Look& s, uint32_t present)
{
    uint32_t mask = 1;
    for (int i = 1; i < kControllers; i++)
        if (s.pads[i] && (present >> i & 1)) mask |= 1u << i;
    return mask;
}

// The pads of the controllers of a mask: what the game's merged pad is to be made of.
std::vector<uint64_t> Members(const Look& s, uint32_t mask)
{
    std::vector<uint64_t> out;
    for (int i = 0; i < kControllers; i++)
        if ((mask >> i & 1) && s.pads[i]) out.push_back(s.pads[i]);
    return out;
}

// The buttons that are held on a pad, as bits; 0 = none.
uint64_t Held(const Mem& m, uint64_t pad)
{
    const uint64_t bits = m.U64(pad + kBits);
    uint64_t held = 0;
    return bits && m.Get(bits, held) ? held : 0;
}

bool AnyHeld(const Mem& m, const std::vector<uint64_t>& pads)
{
    for (uint64_t pad : pads)
        if (Held(m, pad)) return true;
    return false;
}

void SetMask(const Mem& m, const Look& s, uint32_t mask)
{
    m.Put<uint32_t>(s.man + kMask, mask);
}

// ---- the windows of a side: the team selection, and the game plan before a match
// Before a match each side chooses its team in a window of its own (menu::TeamSelectCommon), and then sets up its
// game plan in another (matchPlan::MainMenu, with whatever that opens on top of itself). Such a window belongs to
// the first controller of the side, and it alone is asked: the others on that side have no window. The merged pad
// is no way out here - the game keeps one, and the lowest bit of its mask has to stay controller 1. Instead the
// controller the window belongs to is made to take its input from the pad of whoever on its side presses
// something. A game pad tells what is newly pressed from what itself read the frame before (exe+0x1B563A0), not
// from the pad it reads: the button that is held at the moment of the change counts as pressed in the next frame.

// A side's window: the controller it belongs to, and the others of that side with a pad.
// In a match the game plan that is opened from the pause menu is the same thing - a window for each side, in the
// name of its first controller (seen in the running game, 2026-12-28) - and is shared the same way; it is given
// back when those windows go (a moment later: see Between), and at once when the pause ends, before anybody plays
// again. A match that was paused in another way (the game plan opened directly is a pause of kind 1) has not
// been looked at and is left alone.
struct Shared {
    int owner = 0;
    std::vector<int> others;
};

// The others of controller i's side that can take a turn at its window: a pad, and no window of their own.
std::vector<int> OthersOf(const Look& s, int i, uint32_t present)
{
    std::vector<int> out;
    for (int j = 0; j < kControllers; j++)
        if (j != i && s.pads[j] && (present >> j & 1) && s.side[j] == s.side[i] && s.windows[j].empty() && !s.focus[j]) out.push_back(j);
    return out;
}

std::vector<Shared> SharedWindows(const Look& s, uint32_t present)
{
    std::vector<Shared> out;
    const bool paused = s.match && s.pause && s.pauseKind == 0;
    if (s.match && !paused) return out;
    for (int i = 0; i < kControllers; i++) {
        if (!s.ofSide[i] || !s.focus[i] || !s.users[i] || !s.pads[i] || (s.side[i] != kHome && s.side[i] != kAway)) continue;
        if (paused && s.ofSide[i] != kPlan) continue;
        Shared w;
        w.owner = i;
        w.others = OthersOf(s, i, present);
        if (!w.others.empty()) out.push_back(w);
    }
    return out;
}

// A controller whose window was shared a moment ago has none now, and nothing else has changed: its side is
// between two pages. The pages of the game plan take each other's place in the controller's list, and the one
// that goes and the one that comes are a frame or two apart (seen in the running game, 2026-12-30: at every one
// of 18 changes of page the window was gone at one look and there again at the next, 50 ms later).
const uint32_t kBetween = 10;       // frames a side may be without a window before that counts as the end

bool Between(const Look& s, int i, uint32_t present)
{
    if (s.match && !(s.pause && s.pauseKind == 0)) return false;
    if (!s.users[i] || !s.pads[i] || (s.side[i] != kHome && s.side[i] != kAway)) return false;
    if (!s.windows[i].empty() && s.focus[i]) return false;         // something else has its place
    return !OthersOf(s, i, present).empty();
}

// The controller whose own pad this is; -1: nobody's.
int PadOf(const Look& s, uint64_t pad)
{
    for (int i = 0; i < kControllers; i++)
        if (pad && s.pads[i] == pad) return i;
    return -1;
}

// Makes a controller take its input from the pad of another one on its side - or from its own again, from == who.
// With the game held still, after it was looked at once more. False: not at this moment, nothing was written.
bool Lend(Io& io, const Mem& m, int who, int from, uint32_t present)
{
    Frozen still(io);
    const Look s = LookAt(m);
    if (s.locked || !s.users[who] || !s.pads[who] || !s.pads[from] || s.renew[who] || s.renew[from]) return false;
    if (from != who) {
        bool fits = false;
        for (const Shared& w : SharedWindows(s, present))
            if (w.owner == who)
                for (int j : w.others) fits = fits || j == from;
        if (!fits) return false;
    }
    const uint64_t now = s.inputs[who], to = s.pads[from];
    if (now == to) return true;
    if (PadOf(s, now) < 0) return false;        // what it listens to is nobody's own pad: not for this to change
    int32_t nowRefs = 0, toRefs = -1;
    if (!m.Get(now + kRefs, nowRefs) || !m.Get(to + kRefs, toRefs) || nowRefs < 1 || toRefs < 0 || toRefs >= 1000) return false;
    // In this order a write that fails leaves an object with an owner too many, never too few.
    m.Put<int32_t>(to + kRefs, toRefs + 1);
    m.Put<uint64_t>(s.users[who] + kPadHid, to);
    m.Put<int32_t>(now + kRefs, nowRefs - 1);
    return true;
}

void WaitFrames(const Mem& m, uint32_t frames, double seconds = 2.0)
{
    const uint32_t start = m.U32(m.io.base + kRvaFrame);
    const double end = m.io.Now() + seconds;
    while ((uint32_t)(m.U32(m.io.base + kRvaFrame) - start) < frames) {
        if (m.io.Now() > end) throw Later{ L"游戏没有在更新输入（窗口不在前台？）" };
        m.io.Nap();
    }
}

// The pause button of the pads that are on no side, in a running match.
struct PauseButton {
    static const uint32_t kItself = 10;     // frames in which a pause comes that the game makes itself (it takes three)
    static const uint32_t kAnswer = 60;     // frames the game has for making the pause (it takes three)

    Io& io;
    Mem m;
    uint32_t up = 0;                // whose button was up since the match runs: only then is it a new press
    bool hasPressed = false;        // somebody pressed it while the game may take that press itself
    int pressedBy = 0;
    uint32_t pressedIn = 0;
    bool hasAsked = false;          // a pause was asked for, by whom and in which frame
    int askedBy = 0;
    uint32_t askedIn = 0;

    explicit PauseButton(Io& i) : io(i), m(i) {}

    // Once per look. True when something was written.
    bool LookNow(const Look& s)
    {
        if (hasAsked && Answered(s)) hasAsked = false;
        if (!s.match || s.pause) {
            up = 0;
            hasPressed = false;
            return false;
        }
        if (hasPressed && (uint32_t)(s.frame - pressedIn) >= kItself) {
            hasPressed = false;
            if (!hasAsked && Ask(pressedBy)) return true;
        }
        for (int i = 0; i < kControllers; i++) {
            const uint32_t bit = 1u << i;
            if (!s.pads[i]) {
                up &= ~bit;
            } else if (!(Held(m, s.pads[i]) & kPauseButton)) {
                up |= bit;
            } else if (up & bit) {
                up &= ~bit;
                if (hasAsked || hasPressed) continue;       // one pause is enough
                Play p;
                const bool known = LookPlay(m, s, p);
                if (known && (p.playing & bit)) {
                    io.Say(Fmt(L"控制器 %d 按了暂停键：它选了边，由游戏自己处理", i + 1));
                } else if (!known || ((p.read & bit) && p.allowed)) {
                    hasPressed = true;      // perhaps the game does something about it: that is waited for
                    pressedBy = i;
                    pressedIn = s.frame;
                } else if (Ask(i)) {
                    return true;
                }
            }
        }
        return false;
    }

    // Sets the flag, unless this controller plays (then the game pauses by itself).
    bool Ask(int who)
    {
        bool fine = false, looked = false, known = false;
        Play p;
        uint32_t frame = 0;
        for (int attempt = 0; attempt < 20 && !looked; attempt++) {
            if (attempt) io.Nap();
            Frozen still(io);
            try {
                const Look s = LookAt(m);
                known = LookPlay(m, s, p);
                frame = s.frame;
                looked = true;
            } catch (const Odd&) {      // caught in the middle of something
                continue;
            }
            fine = known && p.allowed && !p.asked && !(p.playing >> who & 1);
            if (fine)
                for (uint64_t at : p.flags) m.Put<uint8_t>(at, 1);
        }
        if (fine) {
            hasAsked = true;
            askedBy = who;
            askedIn = frame;
            io.Say(Fmt(L"写入：「请求暂停」0 -> 1（控制器 %d 按了暂停键，它没有选边）", who + 1));
        } else if (!known || !(p.playing >> who & 1)) {
            io.Say(Fmt(L"控制器 %d 按了暂停键，现在不能暂停", who + 1));
        }
        return fine;
    }

    // The game has made the pause and set the flag back - or it did not, then the flag is set back here.
    bool Answered(const Look& s)
    {
        Play p;
        const bool known = LookPlay(m, s, p);
        const uint32_t waited = s.frame - askedIn;
        if (!s.match) return true;      // the match is over, and its flag gone with it
        if (s.pause && known && !p.asked) {
            io.Say(Fmt(L"暂停了（%u 帧之内），算在控制器 %d 名下；标志已由游戏改回 0", waited, s.pauser + 1));
            return true;
        }
        if (waited < kAnswer) return false;
        TakeBack();
        return true;
    }

    // Sets the flag back if it is still there.
    void TakeBack()
    {
        bool done = false, looked = false;
        for (int attempt = 0; attempt < 20 && !looked; attempt++) {
            if (attempt) io.Nap();
            Frozen still(io);
            try {
                const Look s = LookAt(m);
                Play p;
                const bool known = LookPlay(m, s, p);
                looked = true;
                if (known && p.asked) {
                    for (uint64_t at : p.flags) m.Put<uint8_t>(at, 0);
                    done = true;
                }
            } catch (const Odd&) {
            }
        }
        io.Say(done ? L"写入：「请求暂停」改回 0（游戏没有理会）" : L"「请求暂停」已经是 0");
    }
};

// ---- the commands of a whole team
// A team takes its attack/defence level and its instruction switches from one cursor only (LookTeams); what the
// other pads of the side press for them comes to nothing (seen in the running game, 2027-01-01: of two pads on one
// side the second changed nothing). The game does recognise those presses, each cursor for itself, but its
// record of them is there for an instant inside a frame only and cannot be watched from outside. So the presses
// are recognised here as the game recognises them - up or down twice within a quarter of a second, with neither
// L2 nor L1 held, for the level (exe+0x8B9030, exe+0x8B8A50); a direction with L2 held for a switch - and carried
// out as the game carries them out for its one cursor: the level is counted up or down and the clock put beside
// it (exe+0x4F8350), the switch is turned over (exe+0x4FD4B0, exe+0xA42880). Both copies of the team's data are
// written, with the game held still.
// Left alone: the preset tactics (changing them moves whole blocks of data), and a team that lets the game set
// its level - there the game would set it back.
struct TeamCommands {
    Io& io;
    Mem m;
    bool hasBefore = false;             // what every pad held at the last look is known
    uint64_t before[kControllers] = {};
    struct Tap {
        bool waiting = false;           // pressed once, and the match's clock then
        int32_t at = 0;
    } taps[kControllers][2];            // up, down

    explicit TeamCommands(Io& i) : io(i), m(i) {}

    void Forget()
    {
        hasBefore = false;
        for (auto& pad : taps)
            for (Tap& tap : pad) tap = Tap();
    }

    // Once per look. True when something was written.
    bool LookNow(const Look& s)
    {
        if (!s.match || s.pause) {
            Forget();
            return false;
        }
        const uint64_t directions = kUp | kDown | kLeft | kRight;
        uint64_t held[kControllers] = {};
        bool pressed = false, waiting = false;
        for (int i = 0; i < kControllers; i++) {
            held[i] = s.pads[i] ? Held(m, s.pads[i]) : 0;
            pressed = pressed || (hasBefore && (held[i] & ~before[i] & directions));
            waiting = waiting || taps[i][0].waiting || taps[i][1].waiting;
        }
        bool wrote = false;
        Teams t;
        if ((pressed || waiting) && LookTeams(m, s, t)) {
            for (int i = 0; i < kControllers; i++) {
                // Too late for the second press. (A press is seen here up to a tick after the game has seen it, the
                // first as well as the second: one tick more is let through, so that nothing the game would take from
                // its own cursor is turned down here.)
                for (Tap& tap : taps[i])
                    if (tap.waiting && (uint32_t)(t.clock - tap.at) > (uint32_t)t.window + 1) tap.waiting = false;
                const uint64_t now = hasBefore ? held[i] & ~before[i] & directions : 0;
                if (!now || t.cursor[i] < 0 || !(t.read >> i & 1)) continue;
                int level = 0, slot = -1;
                if (held[i] & kL2) {
                    slot = now & kUp ? 0 : now & kDown ? 1 : now & kLeft ? 2 : 3;
                } else if (!(held[i] & kL1)) {
                    for (int d = 0; d < 2; d++) {
                        if (!(now & (d ? kDown : kUp))) continue;
                        Tap& tap = taps[i][d];
                        if (tap.waiting) level = d ? -1 : 1;
                        else tap.at = t.clock;
                        tap.waiting = !tap.waiting;
                    }
                }
                if (!level && slot < 0) continue;
                const int team = t.team[i];
                // (the team's own cursor: the game takes this press itself; no commander: it goes by another rule)
                if (t.commander[team] < 0 || t.commander[team] == t.cursor[i]) continue;
                wrote = Carry(i, team, level, slot) || wrote;
            }
        } else if (pressed || waiting) {
            for (auto& pad : taps)
                for (Tap& tap : pad) tap = Tap();       // not to be known now: nothing is kept for later
        }
        memcpy(before, held, sizeof held);
        hasBefore = true;
        return wrote;
    }

    // Counts a team's level up or down, or turns one of its switches over: in both copies, with the game held
    // still and everything looked at once more. False: not now, nothing was written.
    bool Carry(int who, int team, int level, int slot)
    {
        const wchar_t* side = team ? L"客队" : L"主队";
        const wchar_t* way = slot < 0 ? (level > 0 ? L"上" : L"下") : slot == 0 ? L"上" : slot == 1 ? L"下" : slot == 2 ? L"左" : L"右";
        std::wstring said;
        bool done = false;
        for (int attempt = 0; attempt < 20 && said.empty(); attempt++) {
            if (attempt) io.Nap();
            Frozen still(io);
            try {
                const Look s = LookAt(m);
                Teams t;
                if (!s.match || s.pause || !LookTeams(m, s, t)) {
                    said = Fmt(L"控制器 %d 的命令没有执行：比赛这时不在进行中", who + 1);
                    break;
                }
                if (t.cursor[who] < 0 || t.team[who] != team || t.commander[team] < 0 || t.commander[team] == t.cursor[who]) {
                    said = Fmt(L"控制器 %d 的命令没有执行：光标的情况刚变了", who + 1);
                    break;
                }
                const uint64_t copies[2] = { t.data[team] + kTeamRead, t.data[team] + kTeamWritten };
                const int first = t.user[t.commander[team]] + 1;
                int32_t preset[2] = {};
                if (!m.Get(copies[0] + kTeamTactics, preset[0]) || !m.Get(copies[1] + kTeamTactics, preset[1])) continue;
                if (preset[0] != preset[1]) continue;           // the game is just changing it: once more
                if (preset[0] < 0 || preset[0] > 2) {
                    said = Fmt(L"控制器 %d 的命令没有执行：球队的数据不是预期的样子", who + 1);
                    break;
                }
                if (slot < 0) {
                    int32_t have[2] = {};
                    uint8_t itself[2] = {};
                    if (!m.Get(copies[0] + kTeamLevel, have[0]) || !m.Get(copies[1] + kTeamLevel, have[1]) ||
                        !m.Get(copies[0] + kTeamTactics + kTacAuto, itself[0]) || !m.Get(copies[1] + kTeamTactics + kTacAuto, itself[1]))
                        continue;
                    if (have[0] != have[1]) continue;
                    if (have[0] < 0 || have[0] > 4) {
                        said = Fmt(L"控制器 %d 的命令没有执行：球队的数据不是预期的样子", who + 1);
                        break;
                    }
                    if (itself[0] || itself[1]) {
                        said = Fmt(L"控制器 %d 连按了两下方向键%s：%s开着自动调节攻防等级，不改", who + 1, way, side);
                        break;
                    }
                    const int32_t to = have[0] + level < 0 ? 0 : have[0] + level > 4 ? 4 : have[0] + level;
                    for (uint64_t copy : copies) {
                        if (to != have[0]) m.Put<int32_t>(copy + kTeamLevel, to);
                        m.Put<int32_t>(copy + kTeamLevelAt, t.clock);
                    }
                    said = to != have[0] ? Fmt(L"写入：%s攻防等级 %d -> %d（控制器 %d 连按两下方向键%s；这一方的命令游戏只认控制器 %d）", side, have[0], to,
                                               who + 1, way, first)
                                         : Fmt(L"写入：%s攻防等级已经是 %d，只记下时刻（控制器 %d 连按两下方向键%s）", side, to, who + 1, way);
                } else {
                    const uint64_t at = kTeamTactics + kTacSlots + (uint64_t)(slot + 4 * preset[0]) * kTacSlot;
                    int32_t which[2] = {};
                    uint8_t on[2] = {};
                    if (!m.Get(copies[0] + at, which[0]) || !m.Get(copies[1] + at, which[1]) || !m.Get(copies[0] + at + kSlotOn, on[0]) ||
                        !m.Get(copies[1] + at + kSlotOn, on[1]))
                        continue;
                    if (on[0] != on[1] || which[0] != which[1]) continue;
                    if (on[0] > 1 || which[0] < 0 || which[0] > 17) {
                        said = Fmt(L"控制器 %d 的命令没有执行：球队的数据不是预期的样子", who + 1);
                        break;
                    }
                    for (uint64_t copy : copies) m.Put<uint8_t>(copy + at + kSlotOn, on[0] ? 0 : 1);
                    said = Fmt(L"写入：%s战术开关 %d %s -> %s（控制器 %d 按住 L2 按了方向键%s；这一方的命令游戏只认控制器 %d）", side, slot + 1,
                               on[0] ? L"开" : L"关", on[0] ? L"关" : L"开", who + 1, way, first);
                }
                done = true;
            } catch (const Odd&) {      // caught in the middle of something
                continue;
            }
        }
        io.Say(said.empty() ? Fmt(L"控制器 %d 的命令没有执行：游戏一直在改这块数据", who + 1) : said);
        return done;
    }
};

} // namespace

// The game's own mask on the screen that is up: 0 on the title screen, 1 everywhere else. The game sets it to 1
// the moment a button is pressed on the title screen (exe+0xA9A6C0, which asks controller 1 alone), and back to 0
// in two places that lead there again; nothing else of the game writes it.
uint32_t MaskOfScreen(const Look& s)
{
    return s.title ? 0 : 1;
}

void SwitchOn(Io& io, int& whoOut, uint32_t& maskOut, uint32_t* restOut)
{
    const Mem m(io);
    Look s = LookTwice(m);
    const std::wstring reason = WhyNot(s);
    if (!reason.empty()) throw Odd{ reason };
    if (!s.on.empty()) throw Odd{ L"已经是合并状态" };
    const int who = Holders(s)[0];
    const uint32_t mask = WantedMask(s, io.Present());
    bool others = false;
    for (int i = 0; i < kControllers; i++) others = others || (i != who && s.pads[i] && (mask >> i & 1));
    if (!others) throw Odd{ Fmt(L"除了控制器 %d，没有别的手柄", who + 1) };
    // On the title screen the mask is still 0 and the game keeps no merged pad. Writing the mask there is what
    // the game does itself when a button is pressed (0 -> 1): its next frame builds the merged pad for whatever
    // the mask holds. Anywhere else a mask of 0 has not been looked at: left alone.
    if (s.mask != 1 && s.mask != mask && !(s.mask == 0 && s.title)) throw Odd{ Fmt(L"掩码是 0x%X，不是 0x1", s.mask) };
    // What is to be left behind: the mask as it was found; when it is ours already (an earlier run could not
    // take it back), what the game has on this screen.
    const uint32_t rest = s.mask == mask ? MaskOfScreen(s) : s.mask;
    if (restOut) *restOut = rest;
    if (s.mask != mask) {
        io.Say(Fmt(L"写入：掩码 0x%X -> 0x%X", s.mask, mask));
        SetMask(m, s, mask);
    }
    try {
        // The game builds the merged pad by itself, within a few frames.
        std::vector<uint64_t> want;
        double end = io.Now() + 2.0;
        for (;;) {
            WaitFrames(m, 4);
            s = LookTwice(m);
            if (s.mask != mask) throw Odd{ Fmt(L"游戏自己改了掩码（0x%X）", s.mask) };
            want = Members(s, mask);
            if (s.steady && Sources(m, s.merged) == want) break;
            if (io.Now() > end) throw Odd{ L"游戏没有拼出预期的合并手柄" };
        }
        // Nothing may be held, or it would count as pressed the moment the input is switched over.
        end = io.Now() + 10.0;
        while (AnyHeld(m, want)) {
            if (io.Now() > end) throw Odd{ L"有手柄一直按着键" };
            if (!WhyNot(LookTwice(m)).empty()) throw Odd{ L"菜单没有了" };
            if (io.Stop()) throw Odd{ L"要停下了" };
            io.Nap();
        }
        for (int attempt = 0; attempt < 50; attempt++) {
            {
                Frozen still(io);
                s = LookAt(m);
                want = Members(s, mask);
                bool fine = !s.locked && s.steady && s.mask == mask && s.on.empty() && WhyNot(s).empty() && Holders(s) == std::vector<int>{ who } &&
                            Sources(m, s.merged) == want && !AnyHeld(m, want);
                for (int32_t renew : s.renew) fine = fine && !renew;
                const uint64_t own = s.pads[who];
                int32_t ownRefs = 0, mergedRefs = -1;
                // In this order a write that fails leaves an object with an owner too many, never too few.
                if (fine && own && m.Get(own + kRefs, ownRefs) && m.Get(s.merged + kRefs, mergedRefs) && ownRefs >= 1 && mergedRefs >= 0 &&
                    mergedRefs < 1000) {
                    m.Put<int32_t>(s.merged + kRefs, mergedRefs + 1);
                    m.Put<uint64_t>(s.users[who] + kPadHid, s.merged);
                    m.Put<int32_t>(own + kRefs, ownRefs - 1);
                    io.Say(Fmt(L"写入：控制器 %d 的输入来源改成合并手柄，引用计数 %d->%d、%d->%d", who + 1, mergedRefs, mergedRefs + 1, ownRefs, ownRefs - 1));
                    whoOut = who;
                    maskOut = mask;
                    return;
                }
            }
            io.Nap();
        }
        throw Odd{ L"等不到可以写入的时机" };
    } catch (...) {
        // Nothing came of it: the mask goes back. (When this cannot be looked at either, that is what is thrown.)
        // (When the game has set the mask itself meanwhile - a button was pressed on the title screen - it is
        // no longer ours and stays.)
        const Look back = LookTwice(m);
        if (back.on.empty() && back.mask == mask && mask != rest) {
            SetMask(m, back, rest);
            io.Say(Fmt(L"写入：掩码恢复成 0x%X", rest));
        }
        throw;
    }
}

void SwitchOff(Io& io, int rest)
{
    const Mem m(io);
    for (int attempt = 0; attempt < 400; attempt++) {
        Look s = LookTwice(m);
        if (s.on.empty()) break;
        int done = -1;
        {
            Frozen still(io);
            s = LookAt(m);
            if (!s.locked && !s.on.empty()) {
                const int who = s.on[0];
                const uint64_t user = s.users[who], own = s.pads[who], old = s.inputs[who];
                // (In the team selection it may be the pad of another controller of its side: that pad has its
                // own controller as well, and is given back like a merged pad the game still has. A single pad
                // that is nobody's any more was unplugged meanwhile: the game makes this controller's game pad
                // anew by itself then, in its next frame.)
                const bool lent = PadOf(s, old) >= 0, lost = !lent && KindOf(m, old) == Single;
                if (!lent && !lost && KindOf(m, old) != Composite) throw Odd{ Fmt(L"控制器 %d 的输入来源不认识，不动它", who + 1) };
                int32_t refs = 0, ownRefs = 0;
                if (lost || !m.Get(old + kRefs, refs) || !m.Get(own + kRefs, ownRefs)) {
                    // read again in a moment
                } else if (refs >= 1) {
                    // the game itself (or somebody else) has the merged pad as well: only our share goes
                    m.Put<int32_t>(own + kRefs, ownRefs + 1);
                    m.Put<uint64_t>(user + kPadHid, own);
                    m.Put<int32_t>(old + kRefs, refs - 1);
                    done = who;
                } else if (!lent) {
                    int32_t nowRefs = 0;
                    const bool other = s.merged && s.steady && m.Get(s.merged + kRefs, nowRefs) && nowRefs >= 1;
                    if (old != s.merged && (!s.merged || other)) {
                        // The game has built another merged pad meanwhile (a pad was plugged in) or keeps none
                        // (its mask is 0), and nobody but this controller has the old one any more. It is put
                        // where the game keeps its merged pad, and the game is made to build that anew: with
                        // that it releases the old one itself.
                        m.Put<int32_t>(own + kRefs, ownRefs + 1);
                        m.Put<uint64_t>(user + kPadHid, own);
                        m.Put<uint64_t>(s.man + kMerged, old);
                        m.Put<uint32_t>(s.man + kMaskBuilt, s.mask ^ 0x80000000);
                        if (s.merged) m.Put<int32_t>(s.merged + kRefs, nowRefs - 1);
                        done = who;
                    }
                }
            }
        }
        if (done >= 0) io.Say(Fmt(L"写入：控制器 %d 的输入来源恢复成它自己的", done + 1));
        else io.Nap();
    }
    const Look s = LookTwice(m);
    if (!s.on.empty()) throw Odd{ L"没有能恢复：" + NamesOf(s.on) + L" 的输入来源还是合并手柄" };
    if (s.mask != 1 && s.mask != 0) {
        // The mask is still the one written here: the game sets no other than 1 and 0. It goes back to what the
        // game had - 0 when it was switched on on the title screen and no button has been pressed there since.
        // A few frames later, so that nobody reads from the merged pad any more when the game releases it.
        const uint32_t to = rest == 0 || rest == 1 ? (uint32_t)rest : MaskOfScreen(s);
        try {
            WaitFrames(m, 4);
        } catch (const Later&) {
        }
        SetMask(m, s, to);
        io.Say(Fmt(L"写入：掩码恢复成 0x%X", to));
    }
}

namespace {

// [(2, confirm), (2, back)] -> 控制器 3 的「确定」「返回」
std::wstring InWords(const std::vector<std::pair<int, int>>& things)
{
    std::wstring out;
    for (int i = 0; i < kControllers; i++) {
        std::wstring actions;
        for (const auto& t : things)
            if (t.first == i) actions += t.second == kConfirm ? L"「确定」" : L"「返回」";
        if (!actions.empty()) out += (out.empty() ? L"" : L"，") + Fmt(L"控制器 %d 的", i + 1) + actions;
    }
    return out;
}

} // namespace

std::vector<Right> OpenRights(Io& io)
{
    const Mem m(io);
    std::vector<Right> changed;
    {
        Frozen still(io);
        const Look s = LookAt(m);
        if (!s.locked)
            for (const auto& todo : LockedOut(s)) {
                const Side& side = s.sides[todo.first];
                m.Put<int32_t>(side.context + kCtxActions + 4 * todo.second, kPressed);
                changed.push_back({ todo.first, side.window, side.context, todo.second });
            }
    }
    if (!changed.empty()) {
        std::vector<std::pair<int, int>> things;
        for (const Right& r : changed) things.push_back({ r.controller, r.action });
        io.Say(L"写入：选边窗口，" + InWords(things) + Fmt(L" %d -> %d", kOff, kPressed));
    }
    return changed;
}

void CloseRights(Io& io, const std::vector<Right>& changed)
{
    const Mem m(io);
    std::vector<std::pair<int, int>> back;
    for (int attempt = 0; attempt < 100; attempt++) {
        bool locked = true;
        {
            Frozen still(io);
            const Look s = LookAt(m);
            locked = s.locked;
            if (!locked)
                for (const Right& r : changed) {
                    const Side& side = s.sides[r.controller];
                    const int inCharge = s.pause ? InChargeOfPause(s) : 0;
                    if (side.there && side.window == r.window && side.context == r.context && side.actions[r.action] == kPressed &&
                        r.controller != inCharge) {
                        m.Put<int32_t>(r.context + kCtxActions + 4 * r.action, kOff);
                        back.push_back({ r.controller, r.action });
                    }
                }
        }
        if (!locked) break;
        io.Nap();
    }
    if (!back.empty()) io.Say(L"写入：选边窗口，" + InWords(back) + Fmt(L" 恢复成 %d", kOff));
}

void Run(Io& io, double minutes, bool follow)
{
    const Mem m(io);
    int on = -1;                            // the controller it is on for
    int rest = -1;                          // ... and the mask the game had by itself then (SwitchOff); -1: not known
    bool hasSaid = false;
    std::wstring said, waited;
    const double end = io.Now() + 60 * minutes;
    std::vector<Right> opened;              // what was switched on in windows of the side selection
    std::vector<std::pair<int, uint64_t>> sides;    // the windows of the side selection ...
    bool hasSides = false;
    uint32_t sidesSince = 0;                // ... and the frame they were first seen in
    PauseButton button(io);
    TeamCommands commands(io);
    bool turns = false;                     // in the team selection a controller listens to another one's pad
    bool hasHeld = false;                   // ... what was held on every controller's pad at the last look is known
    uint64_t heldBefore[kControllers] = {};
    std::wstring sharing;                   // ... and what was last said about who shares a window
    bool wasShared[kControllers] = {};      // ... whose window was shared at the last look (or is between two pages),
    uint32_t sharedAt[kControllers] = {};   //     the frame it was last seen shared in,
    double sharedWhen[kControllers] = {};   //     and the time by the clock

    // Always puts everything back.
    const auto finish = [&]() {
        if (io.Gone()) return;
        SwitchOff(io, rest);
        if (!opened.empty()) CloseRights(io, opened);
        if (button.hasAsked) button.TakeBack();
    };
    try {
        // What an earlier run could not take back (the program was ended by force): that first.
        try {
            if (!LookTwice(m).on.empty()) {
                io.Say(L"上一次留下的合并还在，先恢复");
                SwitchOff(io);
            }
        } catch (const Odd&) {
        }
        bool leave = false;
        while (!leave && io.Now() < end && !io.Stop()) {
            Look s;
            try {
                s = LookTwice(m);
            } catch (const Odd&) {
                if (!io.Gone()) throw;
                io.Say(L"游戏已经退出");
                break;
            }
            const std::wstring reason = WhyNot(s);
            if (follow && button.LookNow(s)) continue;
            if (follow && commands.LookNow(s)) continue;
            std::vector<std::pair<int, uint64_t>> now;
            for (int i = 0; i < kControllers; i++)
                if (s.sides[i].there) now.push_back({ i, s.sides[i].window });
            if (!hasSides || now != sides) {
                sides = now;
                hasSides = true;
                sidesSince = s.frame;
            }
            // (not while the game is still making these windows)
            if (follow && !LockedOut(s).empty() && (uint32_t)(s.frame - sidesSince) >= 10) {
                std::vector<Right> still;
                for (const Right& o : opened)
                    if (s.sides[o.controller].there && s.sides[o.controller].window == o.window) still.push_back(o);
                const std::vector<Right> more = OpenRights(io);
                still.insert(still.end(), more.begin(), more.end());
                opened.swap(still);
            }
            // The team selection and the game plan before a match: the pads of a side take turns at their side's
            // window (see SharedWindows). Not where the menu is one controller's alone: there the merged pad
            // does it, as everywhere.
            const std::vector<Shared> shared = follow && on < 0 && !reason.empty() ? SharedWindows(s, io.Present()) : std::vector<Shared>();
            // A side that is between two pages of the game plan (see Between) is left as it is for that moment:
            // what its controller listens to is not given back, nothing is said, and the merged pad is not
            // started for whoever happens to be the only one with a menu just then. For kBetween frames, and
            // never longer than a second by the clock.
            bool between[kControllers] = {}, waiting = false;
            for (int i = 0; i < kControllers; i++) {
                bool is = false;
                for (const Shared& w : shared) is = is || w.owner == i;
                if (is) {
                    wasShared[i] = true;
                    sharedAt[i] = s.frame;
                    sharedWhen[i] = io.Now();
                } else if (wasShared[i]) {
                    between[i] = follow && on < 0 && (uint32_t)(s.frame - sharedAt[i]) < kBetween && io.Now() - sharedWhen[i] < 1.0 &&
                                 Between(s, i, io.Present());
                    wasShared[i] = between[i];
                    waiting = waiting || between[i];
                }
            }
            if (shared.empty() && waiting) {
                // (What was held at the last look stays what it was: a press made meanwhile counts as new.)
            } else if (shared.empty()) {
                if (turns && !s.on.empty()) {
                    SwitchOff(io, rest);
                    io.Say(L"关闭了：各方自己的窗口没有了，或者那一方只剩一只手柄");
                }
                turns = hasHeld = false;
                sharing.clear();
            } else {
                uint64_t held[kControllers] = {};
                for (int i = 0; i < kControllers; i++) held[i] = s.pads[i] ? Held(m, s.pads[i]) : 0;
                if (!hasHeld) memcpy(heldBefore, held, sizeof held);    // what is held as the screen comes up is no new press
                std::wstring words;
                bool plan = false;
                for (const Shared& w : shared) {
                    std::vector<int> all{ w.owner };
                    all.insert(all.end(), w.others.begin(), w.others.end());
                    plan = plan || s.ofSide[w.owner] == kPlan;
                    words += (words.empty() ? L"" : L"；") + NamesOf(all) +
                             Fmt(L" 同在%s，谁按键谁操作控制器 %d 的窗口", s.side[w.owner] == kHome ? L"主队" : L"客队", w.owner + 1);
                    const int has = PadOf(s, s.inputs[w.owner]);        // whose pad the window listens to
                    if (has < 0) continue;                              // nobody's own pad: left to SwitchOff
                    bool member = false;
                    for (int c : all) member = member || c == has;
                    int to = member ? has : w.owner;                    // that one is no longer of the side: its own again
                    for (int c : all)
                        if (c != has && (held[c] & ~heldBefore[c])) {   // whoever presses something new takes over
                            to = c;
                            break;
                        }
                    if (to != has && Lend(io, m, w.owner, to, io.Present())) {
                        turns = true;
                        io.Say(to == w.owner ? Fmt(L"写入：控制器 %d 改回从自己的手柄取输入", w.owner + 1)
                                             : Fmt(L"写入：控制器 %d 改从控制器 %d 的手柄取输入", w.owner + 1, to + 1));
                    }
                }
                // A controller that listens to another one's pad and no longer shares its window: its own again.
                for (int who : s.on) {
                    bool sharesStill = between[who];
                    for (const Shared& w : shared) sharesStill = sharesStill || w.owner == who;
                    if (!sharesStill && PadOf(s, s.inputs[who]) >= 0 && Lend(io, m, who, who, io.Present()))
                        io.Say(Fmt(L"写入：控制器 %d 改回从自己的手柄取输入", who + 1));
                }
                words = (plan ? L"阵型界面：" : L"选队界面：") + words;
                if (!waiting && words != sharing) {      // (a side between two pages is still one of them)
                    sharing = words;
                    io.Say(words);
                }
                memcpy(heldBefore, held, sizeof held);
                hasHeld = true;
            }
            bool isOn = false;
            for (int i : s.on) isOn = isOn || i == on;
            if (on >= 0 && !isOn) {
                io.Say(Fmt(L"游戏自己重建了控制器 %d 的输入（插拔了手柄？），合并没有了", on + 1));
                on = -1;
                if (s.mask != 1) SwitchOff(io, rest);
                rest = -1;
                leave = !follow;
            } else if (on >= 0 && (!WhyStop(s, on).empty() || s.inputs[on] != s.merged || s.mask != WantedMask(s, io.Present()))) {
                const std::wstring why = WhyStop(s, on);
                // The game writes the mask in two cases only: 1 when a button is pressed on the title screen, 0
                // where it goes back there. Either way it is left with what it wrote.
                const bool byGame = why.empty() && s.mask <= 1;
                SwitchOff(io, rest);        // first of all: in a match every moment counts
                io.Say(L"关闭了：" + (!why.empty() ? why : byGame ? Fmt(L"游戏自己把掩码改成了 0x%X", s.mask) : std::wstring(L"手柄有变化")));
                on = -1;
                rest = -1;
                leave = !follow;
            } else if (on < 0 && (follow || !hasSaid)) {
                if (waiting) {
                    // (a page of the game plan is on its way: whose menu this is will be clear in a moment)
                } else if (reason.empty()) {
                    try {
                        uint32_t mask = 0, found = 1;
                        SwitchOn(io, on, mask, &found);
                        rest = (int)found;
                        said = L"on";
                        hasSaid = true;
                        io.Say(Fmt(L"已打开：%s 都能操作控制器 %d 的菜单", NamesOf(mask).c_str(), on + 1));
                    } catch (const Later& e) {
                        if (waited != e.why) {
                            waited = e.why;
                            io.Say(L"稍后再试：" + e.why);
                        }
                        io.Nap(Io::Long);
                    } catch (const Odd& e) {
                        if (!follow) throw;
                        if (!hasSaid || said != e.why) {
                            said = e.why;
                            hasSaid = true;
                            io.Say(L"没有打开：" + e.why);
                        }
                        io.Nap(Io::Long);
                    }
                } else if (!follow) {
                    throw Odd{ reason };
                }
            }
            if (!leave) io.Nap(on >= 0 ? Io::Short : !shared.empty() || waiting || (s.match && !s.pause) ? Io::Watching : Io::Idle);
        }
    } catch (...) {
        finish();
        throw;
    }
    finish();
}

} // namespace unlock

#ifndef UNLOCK_TEST
// ---------------------------------------------------------------- the thread that does it for the running game
#include "live.h"
#include "log.h"

namespace {

struct GameIo : unlock::Io {
    LiveGame& game;
    HANDLE stop, wake, timer;
    volatile LONG& on;
    volatile LONG& holds;
    volatile LONG& present;
    ULONGLONG asked = 0;        // when the game was last asked whether it is still there, and what came of it
    bool gone = false;

    GameIo(LiveGame& g, HANDLE s, HANDLE w, HANDLE t, volatile LONG& o, volatile LONG& h, volatile LONG& p)
        : game(g), stop(s), wake(w), timer(t), on(o), holds(h), present(p)
    {
    }
    bool Read(uint64_t at, void* buf, size_t size) override { return game.ReadAt(at, buf, size); }
    bool Write(uint64_t at, const void* buf, size_t size) override { return game.WriteAt(at, buf, size); }
    bool Freeze() override { return game.Freeze(); }
    void Thaw() override { game.Thaw(); }
    void Nap(Wait wait) override
    {
        // The short ones are always slept through: what waits with them waits for the game, and is over soon.
        // The long ones end early when something is asked of the thread.
        const DWORD ms = wait == Long ? 500 : wait == Idle ? 50 : wait == Watching ? 8 : 4;
        LARGE_INTEGER due;
        due.QuadPart = -10000LL * (LONGLONG)ms;
        if (ms >= 50) {
            HANDLE either[2] = { stop, wake };
            WaitForMultipleObjects(2, either, FALSE, ms);
        } else if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, 100);
        } else {
            Sleep(ms);
        }
    }
    bool Gone() override
    {
        // (Looking for the game goes through the list of processes: not on every look that failed.)
        const ULONGLONG now = GetTickCount64();
        if (now - asked >= 250) {
            asked = now;
            gone = game.Open() != LiveGame::Ready;
        }
        return gone;
    }
    double Now() override { return GetTickCount64() / 1000.0; }
    void Say(const std::wstring& text) override { Log(L"权限解锁: %s", text.c_str()); }
    bool Stop() override { return !on || holds > 0 || WaitForSingleObject(stop, 0) == WAIT_OBJECT_0; }
    uint32_t Present() override { return (uint32_t)present; }
};

} // namespace

DWORD WINAPI PadUnlock::Entry(void* self)
{
    ((PadUnlock*)self)->Run();
    return 0;
}

bool PadUnlock::Wanted() const
{
    return on_ && holds_ == 0;
}

void PadUnlock::Run()
{
    Log(L"权限解锁: 线程启动");
    // A timer that really comes round every few milliseconds (the default tick is 15.6 ms); the plain kind on
    // systems that do not know the high-resolution one.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    LiveGame game;
    GameIo io(game, stop_, wake_, timer, on_, holds_, present_);
    bool watching = false, saidOn = on_ != 0;
    std::wstring said;          // what last went wrong: said once, not every second
    DWORD cleaned = 0;          // the game (by its process) in which nothing of an earlier run is left
    HANDLE either[2] = { stop_, wake_ };
    Log(saidOn ? L"权限解锁: 开着" : L"权限解锁: 关着");
    for (;;) {
        if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) break;
        if ((on_ != 0) != saidOn) {
            saidOn = on_ != 0;
            Log(saidOn ? L"权限解锁: 打开了" : L"权限解锁: 关掉了");
        }
        // (In this order: whoever waits for `quiet_` after asking for a hold either finds it reset here, or
        // the hold is seen below.)
        ResetEvent(quiet_);
        SettingsData mem;
        const bool ready = holds_ == 0 && game.Open() == LiveGame::Ready && game.ReadSettings(mem) && !(mem.flags & F_XINPUT);
        if (ready != watching && holds_ == 0) {
            watching = ready;
            Log(ready ? L"权限解锁: 开始读取游戏" : L"权限解锁: 停止读取游戏");
        }
        std::wstring wrong;
        try {
            io.base = game.Base();
            io.asked = GetTickCount64();
            io.gone = false;
            if (ready && Wanted()) {
                unlock::Run(io, 1e9, true);     // until it is told to stop
                cleaned = game.Pid();
                said.clear();
            } else if (ready && cleaned != game.Pid()) {
                // Switched off: what a run that was ended by force may have left in this game is taken back.
                unlock::SwitchOff(io);
                cleaned = game.Pid();
            }
        } catch (const unlock::Odd& e) {
            wrong = e.why;
        } catch (const unlock::Later& e) {
            wrong = e.why;
        } catch (const unlock::Failed& e) {
            wrong = e.why;
        }
        if (!wrong.empty() && wrong != said) {
            said = wrong;
            Log(L"权限解锁: 没有做成（%s），过一会儿再试", wrong.c_str());
        }
        SetEvent(quiet_);
        if (WaitForMultipleObjects(2, either, FALSE, 1000) == WAIT_OBJECT_0) break;
    }
    if (timer) CloseHandle(timer);
    Log(L"权限解锁: 线程结束");
}

void PadUnlock::Start(bool on)
{
    InterlockedExchange(&on_, on ? 1 : 0);
    if (thread_) {
        SetEvent(wake_);
        return;
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    quiet_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    thread_ = stop_ && wake_ && quiet_ ? CreateThread(nullptr, 0, Entry, this, 0, nullptr) : nullptr;
    if (!thread_) {
        for (HANDLE h : { stop_, wake_, quiet_ })
            if (h) CloseHandle(h);
        stop_ = wake_ = quiet_ = nullptr;
    }
}

void PadUnlock::SetPresent(uint32_t controllers)
{
    InterlockedExchange(&present_, (LONG)controllers);
}

void PadUnlock::Hold()
{
    InterlockedIncrement(&holds_);
    if (!thread_) return;
    SetEvent(wake_);
    WaitForSingleObject(quiet_, 1000);
}

void PadUnlock::Release()
{
    InterlockedDecrement(&holds_);
    if (thread_) SetEvent(wake_);
}

void PadUnlock::Stop()
{
    if (!thread_) return;
    SetEvent(stop_);
    // It puts back what it has switched on, which takes a few of the game's frames - and seconds when the game
    // does not answer just then.
    WaitForSingleObject(thread_, 15000);
    for (HANDLE h : { thread_, stop_, wake_, quiet_ }) CloseHandle(h);
    thread_ = stop_ = wake_ = quiet_ = nullptr;
}

#else
// ---------------------------------------------------------------- for the checks: the pieces, callable from outside
extern "C" {

struct TestIo {
    int (*read)(uint64_t at, void* buf, size_t size);
    int (*write)(uint64_t at, const void* buf, size_t size);
    int (*freeze)();
    void (*thaw)();
    void (*nap)(int longer);
    int (*gone)();
    double (*now)();
    void (*say)(const wchar_t* text);
    int (*stop)();
    uint64_t base;
};

}

namespace {

struct Outside : unlock::Io {
    const TestIo& t;
    explicit Outside(const TestIo& io) : t(io) { base = io.base; }
    bool Read(uint64_t at, void* buf, size_t size) override { return t.read(at, buf, size) != 0; }
    bool Write(uint64_t at, const void* buf, size_t size) override { return t.write(at, buf, size) != 0; }
    bool Freeze() override { return t.freeze() != 0; }
    void Thaw() override { t.thaw(); }
    void Nap(Wait wait) override { t.nap(wait == Long ? 1 : 0); }
    bool Gone() override { return t.gone() != 0; }
    double Now() override { return t.now(); }
    void Say(const std::wstring& text) override { t.say(text.c_str()); }
    bool Stop() override { return t.stop() != 0; }
};

// 0 done, 1 odd, 2 later, 3 a write or the holding still failed; why: in words.
template <class Doing> int Outcome(const TestIo* io, wchar_t* why, int room, Doing doing)
{
    std::wstring text;
    int code = 0;
    try {
        Outside outside(*io);
        doing(outside);
    } catch (const unlock::Odd& e) {
        code = 1;
        text = e.why;
    } catch (const unlock::Later& e) {
        code = 2;
        text = e.why;
    } catch (const unlock::Failed& e) {
        code = 3;
        text = e.why;
    }
    if (why && room > 0) wcsncpy_s(why, room, text.c_str(), _TRUNCATE);
    return code;
}

} // namespace

extern "C" {

__declspec(dllexport) int unlock_run(const TestIo* io, double minutes, int follow, wchar_t* why, int room)
{
    return Outcome(io, why, room, [&](unlock::Io& o) { unlock::Run(o, minutes, follow != 0); });
}

__declspec(dllexport) int unlock_switch_on(const TestIo* io, int* who, unsigned* mask, wchar_t* why, int room)
{
    return Outcome(io, why, room, [&](unlock::Io& o) {
        uint32_t m = 0;
        unlock::SwitchOn(o, *who, m);
        *mask = m;
    });
}

__declspec(dllexport) int unlock_switch_off(const TestIo* io, wchar_t* why, int room)
{
    return Outcome(io, why, room, [&](unlock::Io& o) { unlock::SwitchOff(o); });
}

// rights: room for 32 of them; count: how many were switched on.
__declspec(dllexport) int unlock_open_rights(const TestIo* io, unlock::Right* rights, int* count, wchar_t* why, int room)
{
    *count = 0;
    return Outcome(io, why, room, [&](unlock::Io& o) {
        const std::vector<unlock::Right> changed = unlock::OpenRights(o);
        for (size_t i = 0; i < changed.size() && i < 32; i++) rights[(*count)++] = changed[i];
    });
}

__declspec(dllexport) int unlock_close_rights(const TestIo* io, const unlock::Right* rights, int count, wchar_t* why, int room)
{
    return Outcome(io, why, room, [&](unlock::Io& o) { unlock::CloseRights(o, std::vector<unlock::Right>(rights, rights + count)); });
}

}
#endif
