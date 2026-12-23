// The window: eight controllers, "update all pads", and applying the result to a running game.
// Everything in it is drawn by the program itself (see draw.h); there are no child controls.
// Every change is written to settings.dat immediately.
#include "app.h"
#include "diag.h"
#include "draw.h"
#include "ds5.h"
#include "forward.h"
#include "help.h"
#include "log.h"
#include "mapping.h"
#include "options.h"
#include "padwin.h"
#include "playerwin.h"
#include "release.h"
#include "rumble.h"
#include "unlock.h"
#include "sysdata.h"
#include "syswin.h"
#include <dbt.h>
#include <shellapi.h>
#include <windowsx.h>

namespace {

const wchar_t kMainClass[] = L"PES2021SettingsPro.Main";
const wchar_t kTitle[] = L"PES2021 Settings Pro " APP_VERSION;
// Device interface class of HID devices, to be told which device arrived or left.
const GUID kHidInterface = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };
const UINT WM_APP_JOIN = WM_APP + 1;    // start a round of "press to take a seat"
const UINT WM_APP_TRAY = WM_APP + 2;    // notification icon callback
const UINT WM_APP_SHOW = WM_APP + 3;    // a second start asks the running window to show itself
const UINT WM_APP_RELEASE = WM_APP + 4; // the look for a newer release has an answer (lParam: ReleaseCheck*, to be deleted)

enum : UINT_PTR { T_POLL = 1, T_GAME, T_REENUM, T_BUZZ, T_RELEASE };
enum { IDM_TRAY_OPEN = 300, IDM_TRAY_EXIT, IDM_TRAY_RELEASE, IDM_TRAY_HELP };
// When to look for a newer release: shortly after the start, then once a day. GitHub can be out of reach for
// a while, so a look that got no answer is repeated sooner, a few times.
const UINT kReleaseFirst = 4000, kReleaseRetry = 60 * 60 * 1000, kReleaseDaily = 24 * 60 * 60 * 1000;

// ---------------------------------------------------------------- layout (at 96 dpi)

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// From the top: the eight controllers, in a card that begins with a bar of what is done about the seats; the
// ways into the other windows; the game (whether it runs and holds what is set here, with "apply"); what
// happened last. (The user settled this arrangement on 2026-12-23, from drafts drawn for it.)
const float kClientW = 560, kClientH = 480;
const Rc kListCard = { 12, 8, 536, 292 };
const float kBarY = 15;                         // the bar at the top of that card
const Rc kUpdate = { 24, kBarY, 116, 28 }, kUp = { 146, kBarY, 30, 28 }, kDown = { 180, kBarY, 30, 28 };
const Rc kKeys = { 216, kBarY, 60, 28 };        // the buttons of the selected controller's pad, in a window of their own
const Rc kKbd = { 362, kBarY, 174, 28 };        // a switch with its label: controller 1 is the keyboard's
const float kRowsTop = 54, kRowX = 18, kRowW = 524;
Rc RowRect(int n) { return { kRowX, kRowsTop + (n - 1) * 30, kRowW, 28 }; }
// In a row, after the pad's name and how it is connected: where the player stands that the controller has chosen
// in the game (kPlayerOff from the row's left end); the dot and the words for the state of the pad, which for a
// pad in use is what is held on it (the dot kStateOff before the row's right end); and at the right end the
// pad's battery, when it tells.
const float kPlayerOff = 196, kStateOff = 162;
// The ways into the other windows, each saying what is inside: the pads (what is known about them and what is set
// for them, the vibration among it), the game's settings file (display, keyboard, audio, online), the game's own
// system settings, the players' personal data, and what can be asked for on a pad.
const Rc kEntryRow = { 12, 308, 536, 46 };
const int kEntries = 5;
Rc EntryRect(int i)
{
    const float w = (kEntryRow.w - (kEntries - 1) * 8) / kEntries;
    return { kEntryRow.x + i * (w + 8), kEntryRow.y, w, kEntryRow.h };
}
const Rc kGameCard = { 12, 362, 536, 50 }, kApply = { 340, 372, 72, 30 }, kAutoApply = { 420, 372, 124, 30 };
const Rc kStatus = { 14, 418, 532, 38 };
const Rc kFooter = { 14, 456, 532, 18 };        // the program's version at its right end, a link


// Things that can be pointed at. 1..8 are the controller rows.
enum {
    E_NONE = 0, E_UPDATE = 20, E_UP, E_DOWN, E_KBD, E_APPLY, E_AUTOAPPLY, E_VERSION, E_KEYS,
    E_PADS = 40, E_SETTINGS, E_SYSTEM, E_PLAYERS, E_HELP,      // in the order of EntryRect
};
enum { DotOff, DotOk, DotWarn };
// The colours a team can have on the game's radar, by the number the game keeps.
const wchar_t* const kRadarColours[sysdata::kRadarColours] = { L"预设", L"白", L"黑", L"黄", L"橙", L"红", L"粉", L"紫", L"蓝", L"绿" };
// What a player asks for on a pad: LT and "back" held, and with them the right stick pushed one way - exactly
// that and nothing else (see PadTick). Which way it is, in the order of the button slots of settings.dat:
enum { WayUp, WayDown, WayLeft, WayRight };
// ... and what comes of it:
enum {
    AskGrab,            // up, the stick let go: this pad takes controller 1, and the game takes all pads in again
    AskYield,           // down, the stick let go: this pad leaves controller 1 to another pad, and the game takes all pads in again
    AskEmptyFirst,      // up or down, held for some seconds: controller 1 is left to the keyboard this time, the game takes all pads in again
    AskHomeColour,      // left, let go: the next colour for the home team on the radar
    AskAwayColour,      // right, let go: the same for the away team
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    HICON smallIcon = nullptr;
    int dpi = 96;
    bool dark = false;
    std::wstring fontFamily = L"Segoe UI";

    std::wstring path;
    bool customPath = false;
    SettingsData cur = {};
    bool fileOk = false;                // the settings file existed and was valid when it was last read
    bool backupDone = false;
    uint64_t fileTime = 0;
    std::wstring deviceSignature;       // GUIDs and paths of the attached pads, to notice changes
    bool enumPending = false;           // a device came or went and the list of pads has not been read again yet
    std::wstring syncTried;             // the situation in which the last automatic apply was attempted
    HDEVNOTIFY deviceNotify = nullptr;
    bool inTray = false;
    UINT taskbarCreated = 0;

    Config cfg;
    Roster roster;
    Seats seats;
    PadInput input;
    LiveGame live;
    RumbleBridge rumble;
    PadUnlock unlock;

    // what the window shows
    PadLabel slotLabel[8];
    std::vector<KeyCap> slotKeys[8];    // what is held on each controller's pad right now
    int selected = 0;                   // controller 1..8, 0 = none
    int hover = 0, pressed = 0;
    bool tracking = false;
    std::wstring status;
    std::wstring gameTitle, gameDetail;
    int gameDot = DotOff;
    bool canApply = false;
    bool gameReady = false;             // the game runs and can be read
    enum { MatchUnknown, MatchOff, MatchOn };
    int match = MatchUnknown;           // at the last look that could tell: a match was going on in the game, or none was
    int radarTries = 0;                 // a match began and the radar colours are still to be put back: looks left to do it
    LiveGame::Players players;          // who plays on which controller in the game, while sides are chosen and in a match
    std::wstring playersLogged;         // ... as it was last written to the log
    LiveGame::Players chosen;           // what the side selection screen last showed
    bool playersConfirmed = false;      // that screen closed with the choice confirmed, and its match is not over yet
    bool wasChoosing = false, wasInMatch = false;       // at the last look: the screen was open; a match was running
    unsigned polls = 0;                 // counts the looks at the pads: some things are looked at every so many

    // a paused match (see WatchPause)
    LiveGame::Pause pause;              // the pause, as it was last seen
    bool pausePads[8] = {};             // while the pause menu is open: the pad the game has on this controller is connected
    ULONGLONG pauserGone = 0;           // since when the pad of the controller that has the pause menu has been gone; 0 while it is there
    std::wstring handoverFailed;        // the situation in which handing the menu over did not work: not tried again while it lasts

    // a newer release of the program (release.h)
    bool releaseBusy = false;           // a look on GitHub is under way
    bool releaseAsked = false;          // ... and it was asked for with a click: its outcome goes into the status line
    int releaseFails = 0;               // looks in a row that got no answer
    bool hasNewer = false;              // a newer release than this program is out
    AppVersion newer;                   // ... and this is it
    Rc versionLink = {};                // where the version in the bottom right corner was drawn

    bool optionsOpen = false;           // one of the windows of options.h is open

    // "press to take a seat" (see StartSeatRound)
    struct Waiting {
        std::wstring path;          // which pad
        unsigned presses = 0;       // its press counter when it was last looked at
        HidRule rules[24] = {};     // the buttons it has: it brings them along when it takes a seat
    };
    std::vector<Waiting> bench;         // connected pads that wait for their player to press something
    int roundFrom = 0;                  // while pads wait: the first controller they are seated on, when a player asked
                                        // for another one than the option says (2 = "controller 1 stays empty"); else 0
    struct Press {
        std::wstring path;          // which pad
        int way = 0;                // the way the right stick is held with LT and "back", and nothing else (WayUp...)
        ULONGLONG since = 0;        // since when it is exactly that
        bool done = false;          // nothing comes of it any more: it had its way by being held long enough, or
                                    // another pad's wish came first; it has to be let go first
    };
    std::vector<Press> presses;         // what is held on the pads right now
    bool holdShown = false;             // the window shows how far a press is that can become a long one
    // A pad that is being shaken as a sign to its player while the vibration thread does not hold it (no game
    // is read): an Xbox-type pad through its driver interface, a PS5 pad on a cable through reports of its own.
    struct Buzz {
        HANDLE pad;                 // the driver interface; INVALID_HANDLE_VALUE for a PS5 pad
        ds5::Pad* ps5;              // ... which is this one, null otherwise
        int steps;                  // on and off, this many more times
        std::wstring path;          // which pad
    };
    std::vector<Buzz> buzzing;
    std::vector<std::wstring> lowSaid;  // pads (by device path) whose low battery the status line has told of
};
App* g = nullptr;

int From() { return g->cfg.keyboardFirst ? 2 : 1; }

// The first controller that pads are seated on while a round of "press to take a seat" is open.
int RoundFrom() { return !g->bench.empty() && g->roundFrom ? g->roundFrom : From(); }

bool SamePadPath(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// The entry of a pad that waits to take a seat; null when it does not wait.
App::Waiting* Benched(const PadDevice& d)
{
    for (App::Waiting& w : g->bench)
        if (SamePadPath(w.path, d.path)) return &w;
    return nullptr;
}

bool Seated(const PadDevice& d)
{
    for (int n = 1; n <= 8; n++)
        if (GuidEq(g->cur.hid[n].guid, d.instance)) return true;
    return false;
}

void Repaint()
{
    if (g->hwnd) InvalidateRect(g->hwnd, nullptr, FALSE);
}

void SetStatus(const std::wstring& text)
{
    Log(L"状态栏: %s", text.c_str());
    g->status = text;
    Repaint();
}

// "Controller (Xbox One For Windows) #2" -> "Xbox One #2", "DualSense Wireless Controller #2" -> "DualSense #2"
std::wstring ShortName(const std::wstring& name)
{
    static const wchar_t kSony[] = L" Wireless Controller";
    const size_t sony = name.find(kSony);
    if (name.compare(0, 9, L"DualSense") == 0 && sony != std::wstring::npos) return name.substr(0, sony) + name.substr(sony + wcslen(kSony));
    static const wchar_t kHead[] = L"Controller (", kTail[] = L" For Windows)";
    size_t head = name.find(kHead), tail = name.find(kTail);
    if (head != 0 || tail == std::wstring::npos) return name;
    const size_t start = wcslen(kHead);
    return name.substr(start, tail - start) + name.substr(tail + wcslen(kTail));
}

// The pads for whatever is settled with the running game about its controllers, and for the record of who sits
// where: the connected ones, and the PS5 pads on Bluetooth that are switched off. To this window and to the
// seating those are not connected - but the game holds on to them all the same, and DirectInput goes on numbering
// them with the others (PadInput::ForGame).
std::vector<PadDevice> GamePads()
{
    return g->input.ForGame();
}

// Connected pads that could sit somewhere but do not - leaving out those that wait for their player to press something.
int UnseatedCount()
{
    int count = 0;
    for (const PadDevice& d : g->input.Devices())
        if (!d.ignored && !Seated(d) && !Benched(d)) count++;
    return count;
}

bool Enabled(int id)
{
    const int n = g->selected;
    const bool movable = n >= 1 && !GuidIsNull(g->cur.hid[n].guid);
    switch (id) {
    case E_UP: return movable && n >= 2;
    case E_DOWN: return movable && n <= 7;
    case E_KEYS: return movable && g->input.Find(g->cur.hid[n].guid) != nullptr;    // the pad has to be there to press its buttons
    case E_APPLY: return g->canApply;
    }
    return true;
}

// ---------------------------------------------------------------- state shown in the window

// The option "the radar colours go back to 'as the kits' whenever a match begins" (its switch is in the system
// settings window): a colour that was picked for the kits of one match does not fit those of the next.
// Looked at twice a second. A match begins when the game is seen without a match and then with one; a match that
// is running when it is first looked at (this program was started later than the match) keeps its colours, and so
// does one during which the game could not be read for a moment. The colours are written into the running game
// only, never into a save: the game saves them itself.
void WatchMatch()
{
    bool running = false;
    if (!g->gameReady || !g->live.ReadMatch(running)) {
        // No game, or another one: what is seen there first is not a beginning.
        if (!g->gameReady) {
            g->match = App::MatchUnknown;
            g->radarTries = 0;
        }
        return;
    }
    const int was = g->match;
    g->match = running ? App::MatchOn : App::MatchOff;
    if (was == App::MatchOff && running) {
        Log(L"比赛: 开始了");
        g->radarTries = g->cfg.radarReset ? 10 : 0;     // five seconds to get it done, should the game not be readable at once
    } else if (was == App::MatchOn && !running) {
        Log(L"比赛: 结束了");
        g->radarTries = 0;
    }
    if (!g->radarTries || !running) return;
    if (!g->cfg.radarReset) {       // switched off meanwhile
        g->radarTries = 0;
        return;
    }
    int colour[2] = {};
    const int done = ResetRadarColours(g->live, colour);
    if (done < 0) {
        if (--g->radarTries == 0) Log(L"雷达颜色: 比赛开始了，但游戏的系统设置读不到或写不进，颜色没有改");
        return;
    }
    g->radarTries = 0;
    if (done == 0) {
        Log(L"雷达颜色: 比赛开始，两队本来就是预设");
        return;
    }
    const std::wstring had = Fmt(L"主队 %s、客队 %s", kRadarColours[std::min(colour[0], sysdata::kRadarColours - 1)],
        kRadarColours[std::min(colour[1], sysdata::kRadarColours - 1)]);
    Log(L"雷达颜色: 比赛开始，原来是%s，已改回预设", had.c_str());
    SetStatus(L"比赛开始：雷达颜色（原来是" + had + L"）已恢复成预设。");
}

void UpdateGame()
{
    std::wstring title = L"游戏未运行", detail = L"改动在启动游戏时生效";
    int dot = DotOff;
    bool canApply = false;
    if (g->customPath) {
        g->gameReady = false;
        title = L"未连接游戏";
        detail = L"正在编辑指定的设置文件";
    } else {
        const LiveGame::State state = g->live.Open();
        const bool wasReady = g->gameReady;
        g->gameReady = state == LiveGame::Ready;
        if (g->gameReady && !wasReady) {
            // Where the game is: what it has installed is looked up there, also while it does not run.
            const std::wstring folder = g->live.Folder();
            if (!folder.empty() && folder != g->cfg.gameFolder) {
                g->cfg.gameFolder = folder;
                g->cfg.Save();
                Log(L"游戏目录: %s", folder.c_str());
            }
        }
        switch (state) {
        case LiveGame::NotRunning: break;
        case LiveGame::NoAccess: title = L"游戏运行中", detail = L"无法访问（权限不足）", dot = DotWarn; break;
        case LiveGame::WrongBuild: title = L"游戏运行中", detail = L"这个版本要重启游戏才生效", dot = DotWarn; break;
        case LiveGame::NotReady: title = L"游戏正在启动", detail.clear(); break;
        case LiveGame::Ready: {
            SettingsData mem;
            title = L"游戏运行中";
            detail.clear();
            if (!g->live.ReadSettings(mem)) break;
            if (mem.flags & F_XINPUT) {
                detail = L"XInput 模式，重启游戏后生效";
                dot = DotWarn;
            } else {
                const bool synced = g->live.InSync(g->cur, GamePads());
                detail = synced ? L"已同步" : L"有改动未应用";
                dot = synced ? DotOk : DotWarn;
                canApply = true;
                // The pads that get their vibration from this tool.
                const RumbleBridge::Status rumble = g->rumble.GetStatus();
                if (rumble.watching && rumble.pads > 0) {
                    if (rumble.gameOff) detail += L" · 游戏内震动已关";
                    else if (rumble.triggerPads > 0) detail += Fmt(L" · 震动 %d 只，扳机 %d 只", rumble.pads, rumble.triggerPads);
                    else detail += Fmt(L" · 震动 %d 只", rumble.pads);
                }
            }
            break;
        }
        }
    }
    if (title == g->gameTitle && detail == g->gameDetail && dot == g->gameDot && canApply == g->canApply) return;
    Log(L"游戏: %s %s", title.c_str(), detail.c_str());
    g->gameTitle = title;
    g->gameDetail = detail;
    g->gameDot = dot;
    g->canApply = canApply;
    Repaint();
}

bool SameSeats(const LiveGame::Players& a, const LiveGame::Players& b)
{
    for (int c = 0; c < 8; c++)
        if (a.seat[c].taken != b.seat[c].taken || a.seat[c].side != b.seat[c].side || a.seat[c].data != b.seat[c].data) return false;
    return true;
}

// Who plays on which controller in the game. Looked at twice a second: it changes while the players choose their
// sides, and nothing tells when.
// Outside the side selection screen the game only holds what was last confirmed there. That is who plays while a
// match runs - and already from the moment the screen closes with just that in its rows (the choice was confirmed,
// the match is being set up) until the match is over. At any other time it is left over from an earlier match,
// and nothing is shown.
void UpdatePlayers()
{
    LiveGame::Players now;
    if (g->gameReady) g->live.ReadPlayers(now);     // left empty when it cannot be read
    const bool choosing = now.choosing, inMatch = now.inMatch;
    if (choosing) {
        g->chosen = now;
        g->playersConfirmed = false;
    } else {
        if (g->wasChoosing) g->playersConfirmed = SameSeats(now, g->chosen);
        if (g->wasInMatch && !inMatch) g->playersConfirmed = false;
        if (!inMatch && !g->playersConfirmed) now = LiveGame::Players();
    }
    g->wasChoosing = choosing;
    g->wasInMatch = inMatch;
    if (!now.Any()) now = LiveGame::Players();      // the teams only matter while somebody plays
    if (now.Same(g->players)) return;
    g->players = now;
    static const wchar_t* const kSide[3] = { L"中间", L"主队", L"客队" };
    std::wstring who;
    for (int c = 0; c < 8; c++) {
        const LiveGame::Players::Seat& s = now.seat[c];
        if (s.taken) who += Fmt(L" 控制器%d=%s(%s)", c + 1, s.data < 0 ? L"未选玩家" : s.name.c_str(), kSide[s.side]);
    }
    if (who != g->playersLogged) Log(L"游戏里的玩家:%s", who.empty() ? L" 没有控制器入座" : who.c_str());
    g->playersLogged = who;
    Repaint();
}

// How long the pad of the player who has the pause menu has to be gone before the menu is handed over by itself:
// a pad that drops out for a moment is back sooner.
const ULONGLONG kPauseGrace = 2000;

// While the main window makes the game take pads in anew, or hands a menu to another controller, nothing of
// unlock.h is switched on in the game.
struct UnlockHeld {
    UnlockHeld() { g->unlock.Hold(); }
    ~UnlockHeld() { g->unlock.Release(); }
};

// On which controllers a pad is really there, as the game has them: the pad the game holds on the controller is
// one this program sees connected. (What is set here may not have reached the game yet; and the game goes on
// holding a pad on Bluetooth that was switched off.) False when the game cannot be read.
bool PadsInGame(bool there[8])
{
    std::vector<LiveGame::GameDevice> devices;
    if (!g->live.ReadDevices(devices)) return false;
    std::fill(there, there + 8, false);
    for (const LiveGame::GameDevice& d : devices) {
        if (d.slot < 0 || d.slot > 7) continue;
        for (const PadDevice& p : g->input.Devices())
            if (SamePadPath(p.path, d.path)) there[d.slot] = true;
    }
    return true;
}

// Hands the pause menu to controller 1, because the pad of the player who has it is gone. pad: a pad is
// connected on controller 1 (otherwise it is the keyboard's).
bool HandPauseToFirst(bool pad)
{
    const int from = g->pause.menu;
    std::wstring detail;
    // (The pads are put together again afterwards, for controller 1.)
    const UnlockHeld held;
    const LiveGame::PauseHandover r = g->live.HandPause(0, detail);
    Log(L"暂停菜单: 控制器 %d 的手柄不在了，交给控制器 1: %s。%s", from + 1, LiveGame::HandoverText(r), detail.c_str());
    if (r != LiveGame::HandedOver) {
        SetStatus(Fmt(L"控制器 %d 的手柄断开了，暂停菜单没能交给控制器 1：%s。", from + 1, LiveGame::HandoverText(r)));
        return false;
    }
    g->pauserGone = 0;
    g->handoverFailed.clear();
    LiveGame::Pause now;
    if (g->live.ReadPause(now)) g->pause = now;
    SetStatus(Fmt(L"控制器 %d 的手柄断开了：暂停菜单已交给控制器 1，%s。", from + 1, pad ? L"用它的手柄继续" : L"它没有手柄，用键盘继续"));
    return true;
}

// A paused match. Looked at twice a second: who paused is shown in the window - and the pause menu takes the
// input of that player's controller alone, so with his pad gone nobody could go on with the match. Then the menu
// is handed to controller 1: that one always has somebody, be it with the keyboard. That writes into the running
// game, and only that. (The option "PauseHandover", which only the file can set, switches it off.)
void WatchPause()
{
    LiveGame::Pause now;
    if (g->gameReady && !g->live.ReadPause(now)) return;       // cannot be told at this moment: as it was
    const LiveGame::Pause was = g->pause;
    g->pause = now;
    bool changed = now.paused != was.paused || now.by != was.by || now.kind != was.kind || now.menu != was.menu ||
                   memcmp(now.room, was.room, sizeof now.room) != 0;
    if (now.paused != was.paused || now.by != was.by || now.kind != was.kind || (now.menu < 0) != (was.menu < 0) || now.note != was.note) {
        if (!now.paused) Log(L"比赛: 暂停结束");
        else if (now.menu >= 0) Log(L"比赛: 暂停着（控制器 %d，方式 %d），暂停菜单在最前面", now.by + 1, now.kind);
        else Log(L"比赛: 暂停着（控制器 %d，方式 %d），暂停菜单交不了：%s", now.by + 1, now.kind, now.note.c_str());
    }
    if (!now.paused || now.menu < 0) {
        changed = changed || g->pauserGone != 0;
        g->pauserGone = 0;
        g->handoverFailed.clear();
        if (changed) Repaint();
        return;
    }

    // The pause menu is open and takes the input of one controller. Is that controller's pad there?
    bool there[8];
    if (!PadsInGame(there)) {
        if (changed) Repaint();
        return;
    }
    changed = changed || memcmp(there, g->pausePads, sizeof there) != 0;
    memcpy(g->pausePads, there, sizeof there);
    const int user = now.menu;
    if (changed) {
        std::wstring pads;
        for (int c = 0; c < 8; c++)
            if (there[c]) pads += Fmt(L" %d", c + 1);
        Log(L"暂停菜单: 归控制器 %d；控制器 1 %s；手柄在的控制器:%s", user + 1, user == 0 ? L"就是它" : now.room[0] ? L"接得了" : L"接不了",
            pads.empty() ? L" 无" : pads.c_str());
    }
    // Gone is a pad that was there. Controller 1 without a pad is the keyboard's, whose player is there: its pad
    // is gone only when the seat is kept for one that dropped out.
    const bool gone = !there[user] && (user != 0 || !GuidIsNull(g->cur.hid[1].guid));
    if (!gone) {
        changed = changed || g->pauserGone != 0;
        g->pauserGone = 0;
        g->handoverFailed.clear();
    } else if (!g->pauserGone) {
        g->pauserGone = GetTickCount64();
        changed = true;
        Log(L"比赛: 暂停着，控制器 %d 的手柄不在了", user + 1);
        // Controller 1 has the menu already: its player goes on with the keyboard, or with the pad when it is
        // back. The window says so once; there is nothing to hand over.
        if (user == 0) SetStatus(L"控制器 1 的手柄断开了：暂停菜单在 1 号，用键盘继续，或者等手柄连回来。");
    }
    if (changed) Repaint();
    if (!gone || user == 0 || !g->cfg.pauseHandover || g->enumPending || GetTickCount64() - g->pauserGone < kPauseGrace) return;
    // What did not work is not tried again every half second.
    const std::wstring situation = Fmt(L"%lu|%d", g->live.Pid(), user);
    if (situation == g->handoverFailed) return;
    if (!HandPauseToFirst(there[0])) g->handoverFailed = situation;
}

// Tells the thread that lets every pad work the menus (unlock.h) on which controllers a pad is really there:
// the game goes on holding a pad on Bluetooth that was switched off, with its buttons as they last were.
void WatchUnlock()
{
    bool there[8];
    uint32_t present = 0xFF;
    if (g->gameReady && PadsInGame(there)) {
        present = 0;
        for (int c = 0; c < 8; c++)
            if (there[c]) present |= 1u << c;
    }
    g->unlock.SetPresent(present);
}

// Writes a full snapshot into the log (the same content as the "diag" command).
void LogSnapshot(const wchar_t* why)
{
    LogText(Fmt(L"诊断快照（%s）:", why), DiagFull(g->path, g->fileOk, g->cur, g->input.Devices(), g->roster, g->cfg, g->live));
}

// Logs the pads in detail whenever the set of attached pads changed.
void LogDevicesIfChanged()
{
    std::wstring signature;
    for (const PadDevice& d : g->input.Devices()) signature += GuidStr(d.instance) + L"|" + d.path + L"\n";
    if (signature == g->deviceSignature) return;
    g->deviceSignature = signature;
    const std::vector<PadDevice>& attached = g->input.Devices();
    LogText(L"手柄详情:", DiagDevices(attached) + L"---- 注册表 ----\r\n" + DiagRegistry(attached, g->cur, g->roster, g->cfg) +
        L"---- XInput ----\r\n" + DiagXInput() + DiagGameDevices(g->live, attached, g->cur));
}

// What is held on the pad of controller n, as the list shows it: the functions its controls are set to.
std::vector<KeyCap> HeldOn(int n)
{
    const PadDevice* d = g->input.Find(g->cur.hid[n].guid);
    PadState state;
    if (!d || !d->active || !g->input.Last(d->instance, state)) return {};
    // A PlayStation pad's keys under the names that are printed on it.
    return KeyCaps(HeldIn(g->cur.hid[n].rule, state, d->hasAxis), d->hasAxis, d->playStation);
}

bool SameCaps(const std::vector<KeyCap>& a, const std::vector<KeyCap>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i].free != b[i].free || a[i].text != b[i].text) return false;
    return true;
}

// full: recompute who sits where. Otherwise only the input lights and what is held are updated.
void RefreshList(bool full)
{
    const std::vector<PadDevice>& attached = g->input.Devices();
    bool changed = full;
    for (int n = 1; n <= 8; n++) {
        const GUID& guid = g->cur.hid[n].guid;
        PadLabel& label = g->slotLabel[n - 1];
        if (full) {
            label = GuidIsNull(guid) ? PadLabel() : DescribePad(guid, attached, g->roster, g->cfg);
        } else if (label.attached) {
            const PadDevice* d = g->input.Find(guid);
            const bool active = d && d->active;
            changed = changed || active != label.active;
            label.active = active;
        }
        std::vector<KeyCap> keys;
        if (label.attached && label.active) keys = HeldOn(n);
        if (!SameCaps(keys, g->slotKeys[n - 1])) {
            g->slotKeys[n - 1].swap(keys);
            changed = true;
        }
    }
    if (changed) Repaint();
}

// ---------------------------------------------------------------- actions

// keepVacant: a controller that became empty remembers its pad, so the pad returns to it when it comes back.
// automatic: nobody asked for this change (a pad was plugged in). The running game is then only given what
// leaves the pads in use alone; see LiveGame::ApplyMode.
// rematch: a running game is to take all its pads in again, also when it holds this table already.
void Commit(const SettingsData& next, const std::wstring& what, bool keepVacant, bool automatic, bool rematch = false)
{
    const UnlockHeld held;
    CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, g->cfg.live && !g->customPath,
        rematch ? LiveGame::Full : automatic ? LiveGame::LightOnly : LiveGame::Auto, g->live, g->roster, GamePads(), g->cfg);
    if (c.ok) {
        if (c.written) g->backupDone = true;
        g->cur = next;
        g->fileTime = FileWriteTime(g->path);
        g->seats.Remember(g->cur, GamePads(), keepVacant);
        g->seats.Save();
        SetStatus(what + c.message);
    } else {
        SetStatus(c.message);
    }
    RefreshList(true);
    UpdateGame();
}

void StartSeatRound(const PadDevice* first, int from = 0, const wchar_t* keys = L"");
void BenchChanged();

void DoAssign(AssignRequest::Op op)
{
    AssignRequest rq;
    rq.op = op;
    rq.from = op == AssignRequest::Add ? RoundFrom() : From();
    rq.seats = &g->seats;
    for (const App::Waiting& w : g->bench) {
        // The pads that wait keep waiting when new pads are seated; whenever they do get a seat, they bring their buttons.
        const PadDevice* d = nullptr;
        for (const PadDevice& o : g->input.Devices())
            if (SamePadPath(o.path, w.path)) d = &o;
        if (d && op == AssignRequest::Add) rq.waiting.push_back(d->instance);
        AssignRequest::Carried c;
        c.path = w.path;
        memcpy(c.rules, w.rules, sizeof c.rules);
        rq.carried.push_back(c);
    }
    SettingsData next;
    AssignResult r = BuildAssignment(g->cur, g->input.Devices(), g->roster, g->cfg, rq, next);
    if (!r.ok) {
        // More pads than controllers: the players say who is in by pressing something.
        if (op == AssignRequest::Update && r.leftOut) StartSeatRound(nullptr);
        else SetStatus(r.message);
        return;
    }
    if (op != AssignRequest::Add && !g->bench.empty()) {
        g->bench.clear();       // a layout that was asked for seats everybody: nobody waits any more
        BenchChanged();
    }
    // Seating new pads is the one assignment that happens without being asked for.
    Commit(next, r.message, op == AssignRequest::Add, op == AssignRequest::Add);
}

void MoveSlot(int n, int delta)
{
    int m = n + delta;
    if (n < 1 || n > 8 || m < 1 || m > 8) return;
    SettingsData next = g->cur;
    std::swap(next.hid[n], next.hid[m]);
    g->selected = m;
    Commit(next, Fmt(L"已交换控制器 %d 和 %d。", n, m), false, false);
}

// Pads of one model swap GUIDs when one of them comes or goes: keep every seated pad on its controller.
void FollowSeats()
{
    SettingsData next = g->cur;
    std::vector<std::wstring> waiting;
    for (const App::Waiting& w : g->bench) waiting.push_back(w.path);
    // (With the pads that are switched off: they do not count as connected, but DirectInput goes on numbering
    // them with the others, so their GUIDs move like everybody's and their seats have to follow.)
    if (g->seats.Reconcile(next, GamePads(), &waiting)) Commit(next, L"同型号手柄的编号变了，已按原来的座位调整。", true, true);
}

// Brings the running game in line when it does not hold what it should - as far as that is possible without
// disturbing the pads in use; anything more waits for the user to press "apply".
// retry: try again even if the same situation was already tried (something changed that may have fixed it).
void SyncGame(const wchar_t* why, bool retry)
{
    if (!g->cfg.live || g->customPath) return;
    if (g->live.Open() != LiveGame::Ready) return;
    SettingsData mem;
    if (!g->live.ReadSettings(mem) || (mem.flags & F_XINPUT)) return;
    const std::vector<PadDevice> pads = GamePads();
    if (g->live.InSync(g->cur, pads)) {
        g->syncTried.clear();
        return;
    }
    // A situation that cannot be brought in line - a pad the game refuses to open, a change that needs the full
    // re-apply - is tried and reported once, not on every timer tick.
    std::wstring situation = Fmt(L"%lu|", g->live.Pid()) + g->deviceSignature;
    for (int n = 1; n <= 8; n++) situation += GuidStr(g->cur.hid[n].guid);
    if (!retry && situation == g->syncTried) return;
    g->syncTried = situation;
    Log(L"自动应用（%s）: 游戏里的手柄表与设置不一致", why);
    const ULONGLONG start = GetTickCount64();
    const UnlockHeld held;
    LiveGame::ApplyResult r = g->live.Apply(g->cur, LiveGame::LightOnly, pads);
    std::wstring message = DescribeLive(r, g->cur, pads, g->roster, g->cfg);
    LogLive(r, GetTickCount64() - start, message, g->live, g->cur, pads);
    if (r.retryLater) g->syncTried.clear();     // the game's pads were changing just then: the next tick tries again
    else if (!message.empty()) SetStatus(message);
    UpdateGame();
}

// Connected pads without a controller are seated as they come: a new pad takes the lowest free controller, one
// that comes back the controller it had. Returns true when the seats were changed (and with that applied).
bool SeatNewPads()
{
    const int unseated = UnseatedCount();
    if (!unseated) return false;
    Log(L"自动更新: 有 %d 个手柄没有入座", unseated);
    DoAssign(AssignRequest::Add);       // seats what fits; says so when the controllers are full
    return true;
}

void TidyBench();
std::wstring PadName(const PadDevice& d);

// Asks the pads that tell about their battery - those that were not asked for a minute, or all of them - and
// says so in the status line when one has run low: once every time it does.
void WatchBatteries(bool all)
{
    if (!g->input.ReadBatteries(all)) return;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored || d.path.empty()) continue;
        size_t said = g->lowSaid.size();
        for (size_t i = 0; i < g->lowSaid.size(); i++)
            if (SamePadPath(g->lowSaid[i], d.path)) said = i;
        if (!d.battery.Low()) {
            if (said < g->lowSaid.size()) g->lowSaid.erase(g->lowSaid.begin() + said);      // charged again: the next time counts anew
            continue;
        }
        if (said < g->lowSaid.size()) continue;
        g->lowSaid.push_back(d.path);
        int seat = 0;
        for (int n = 1; n <= 8; n++)
            if (GuidEq(g->cur.hid[n].guid, d.instance)) seat = n;
        SetStatus(seat ? Fmt(L"控制器 %d 的手柄（%s）电量低。", seat, PadName(d).c_str()) : L"「" + PadName(d) + L"」电量低。");
    }
    Repaint();
}

void Reenumerate()
{
    g->input.Refresh(g->cfg);
    for (const PadDevice& d : g->input.Devices()) g->roster.Seen(d);
    g->roster.Save();
    WatchBatteries(false);      // those of the pads that are new
    RefreshList(true);
    LogDevicesIfChanged();
    FollowSeats();
    // Who sits where is kept by device path. A pad that came back as a new device instance takes its controller
    // over without the settings changing, so the record is brought up to date here and not only after a write.
    g->seats.Remember(g->cur, GamePads(), true);
    g->seats.Save();
    TidyBench();
    if (SeatNewPads()) return;
    // Pads came or went: the game may have missed one, or know one under an older GUID. Bring it in line.
    SyncGame(L"手柄有变化", true);
}

void LoadFile(bool first)
{
    SettingsData s;
    LoadResult res = LoadSettings(g->path, s);
    g->fileOk = res == LoadResult::Ok;
    Log(L"读取设置文件: %s（%s）", g->path.c_str(), res == LoadResult::Ok ? L"成功" : res == LoadResult::Missing ? L"不存在" : L"无效或读不了");
    if (res == LoadResult::Ok) {
        g->cur = s;
        SetStatus(first ? L"就绪。" : L"设置文件被其他程序修改过，已重新读取。");
        if (!first) {
            g->seats.Remember(g->cur, GamePads(), true);
            g->seats.Save();
        }
    } else if (first) {
        InitDefaultSettings(g->cur);
        SetStatus(res == LoadResult::Missing ? L"还没有 settings.dat，第一次更新时会按游戏默认值新建。"
                                             : L"settings.dat 无法读取或内容无效，第一次更新时会按游戏默认值重建。");
    }
    g->fileTime = FileWriteTime(g->path);

    // This tool seats the pads itself, up to eight of them, which the game only does in DirectInput mode. A file
    // that says XInput (the game's own default, and what the official program may have written) is switched over.
    if (res == LoadResult::Ok && (g->cur.flags & F_XINPUT)) {
        SettingsData next = g->cur;
        next.flags &= ~(uint32_t)F_XINPUT;
        CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, false, LiveGame::Auto, g->live, g->roster, GamePads(), g->cfg);
        if (c.ok) {
            if (c.written) g->backupDone = true;
            g->cur = next;
            g->fileTime = FileWriteTime(g->path);
            SetStatus(L"设置文件原来是 XInput 模式，已改为 DirectInput（8 只手柄都能用）；游戏正开着的话要重启一次。");
        } else {
            SetStatus(c.message);
        }
    }
}

void ApplyNow()
{
    // Something is not applied yet: get it across the least disturbing way. Everything is in line already:
    // the button then means "match all pads again", the remedy when a pad does not respond in the game.
    const std::vector<PadDevice> pads = GamePads();
    const bool synced = g->live.Open() == LiveGame::Ready && g->live.InSync(g->cur, pads);
    Log(L"应用: %s", synced ? L"已经一致，让游戏重新匹配所有手柄" : L"有改动未应用");
    const ULONGLONG start = GetTickCount64();
    const UnlockHeld held;
    LiveGame::ApplyResult r = g->live.Apply(g->cur, synced ? LiveGame::Full : LiveGame::Auto, pads);
    std::wstring message = DescribeLive(r, g->cur, pads, g->roster, g->cfg);
    LogLive(r, GetTickCount64() - start, message, g->live, g->cur, pads);
    SetStatus(message.empty() ? L"游戏没有在运行，改动会在下次启动游戏时生效。" : message);
    UpdateGame();
}

// Starts or re-tunes the thread that forwards the vibration and looks after what PS5 pads show, to what the
// options say. It also runs with the vibration off: the lights are its business as well.
void ApplyVibration()
{
    if (g->customPath) {
        g->rumble.Stop();
        return;
    }
    g->rumble.SetLook(RumbleBridge::LookOf(g->cfg));
    g->rumble.SetQuiet(g->cfg.quietPads);
    g->rumble.SetShare(g->cfg.shareMates, g->cfg.shareRivals);
    g->rumble.Start(g->cfg.vibration == Config::VibrationOff ? RumbleBridge::Off :
        g->cfg.vibration == Config::VibrationStrong ? RumbleBridge::Strong : RumbleBridge::Game, g->cfg.triggerPercent);
}

// Starts the thread that lets every pad do what the game lets one controller do alone (unlock.h), or tells it
// what the option says now.
void ApplyUnlock()
{
    if (g->customPath) {
        g->unlock.Stop();
        return;
    }
    g->unlock.Start(g->cfg.unlock);
}

// ---------------------------------------------------------------- the windows for the other settings (options.h)

// A change made in one of those windows goes into the file at once. A running game is left alone here: the part
// of it that the game can take without a restart is handed over when the window closes (see ShowOptions).
bool EditSettings(const std::function<void(SettingsData&)>& change)
{
    SettingsData next = g->cur;
    change(next);
    CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, false, LiveGame::Auto, g->live, g->roster, GamePads(), g->cfg);
    if (!c.ok) {
        SetStatus(c.message);
        return false;
    }
    if (c.written) g->backupDone = true;
    g->cur = next;
    g->fileTime = FileWriteTime(g->path);
    // A pad keeps the buttons it was given, also the next time it is seated: they go on record with its seat (which
    // is what counts for pads of a model with several pads) and under its GUID.
    g->seats.Remember(g->cur, GamePads(), true);
    g->seats.Save();
    for (int n = 1; n <= 8; n++) g->roster.RememberRules(g->cur.hid[n].guid, g->cur.hid[n].rule);
    g->roster.Save();
    UpdateGame();
    return true;
}

// padButtons: the buttons of the selected controller's pad; otherwise the game's other settings.
void ShowOptions(bool padButtons)
{
    if (g->optionsOpen) return;
    OptionsHost host;
    host.inst = g->inst;
    host.owner = g->hwnd;
    host.dark = g->dark;
    host.fontFamily = g->fontFamily;
    host.input = &g->input;
    host.gameFile = !g->customPath;
    host.applyOnClose = g->cfg.live && !g->customPath;
    host.current = []() -> const SettingsData& { return g->cur; };
    host.edit = EditSettings;
    std::wstring padPath, padName;
    if (padButtons) {
        const PadDevice* pad = g->selected ? g->input.Find(g->cur.hid[g->selected].guid) : nullptr;
        if (!pad) return;
        if (pad->path.empty()) {
            SetStatus(L"读不到这只手柄的设备路径，没法设置它的按键；重新插拔一次再试。");
            return;
        }
        padPath = pad->path;
        padName = ShortName(g->slotLabel[g->selected - 1].name);
    }
    g->optionsOpen = true;
    const OptionsResult r = padButtons ? RunPadButtons(host, padPath, padName) : RunGameSettings(host);
    g->optionsOpen = false;
    if (!r.changed) return;
    // The button tables are something a running game can take. It gets them now, the way everything goes that
    // the user asked for - which for a pad in use, and for the keyboard, is the full re-apply (LiveGame::ApplyMode).
    if (r.buttons) Commit(g->cur, L"按键设置已保存。", true, false);
    else SetStatus(g->customPath ? L"游戏设置已保存到这个设置文件。" : L"游戏设置已保存，下次启动游戏时生效。");
}

// The game's own system settings, in a window that stays open beside this one.
void ShowSystem()
{
    SystemHost host;
    host.inst = g->inst;
    host.owner = g->hwnd;
    host.dark = g->dark;
    host.fontFamily = g->fontFamily;
    host.live = g->customPath ? nullptr : &g->live;
    host.settingsFile = g->path;
    host.radarReset = []() { return g->cfg.radarReset; };
    host.setRadarReset = [](bool on) {
        if (g->cfg.radarReset == on) return;
        g->cfg.radarReset = on;
        g->cfg.Save();
        Log(L"开关:比赛开始时雷达颜色恢复成预设 = %s", on ? L"开" : L"关");
    };
    host.gameFolder = []() { return g->cfg.gameFolder; };
    ShowSystemSettings(host);
}

// Whether somebody plays on controller n (1..8) in the game, as far as it is worth showing. The game goes on
// keeping a player for a controller that stands in the middle after its pad has gone: nobody plays there. So a
// controller's player is shown wherever it stands while a pad is connected to it; without a pad only when it is
// on a side - the keyboard's player, or one whose pad dropped out of a match.
bool Played(int n)
{
    const LiveGame::Players::Seat& seat = g->players.seat[n - 1];
    if (!seat.taken) return false;
    if (seat.side == 1 || seat.side == 2) return true;
    return !GuidIsNull(g->cur.hid[n].guid) && g->slotLabel[n - 1].attached;
}

// The players' personal data, in a window that stays open beside this one as well.
void ShowPlayers()
{
    PlayersHost host;
    host.inst = g->inst;
    host.owner = g->hwnd;
    host.dark = g->dark;
    host.fontFamily = g->fontFamily;
    host.live = g->customPath ? nullptr : &g->live;
    host.settingsFile = g->path;
    // Who plays with which set is what the list of controllers shows: the same is marked in that window.
    host.inUse = [](int sets[8]) {
        for (int c = 0; c < 8; c++) sets[c] = Played(c + 1) ? g->players.seat[c].data : -1;
    };
    // It opens on the player of the controller that is selected here, when that one plays.
    if (g->selected && Played(g->selected)) host.first = g->players.seat[g->selected - 1].data;
    ShowPlayerData(host);
}

std::wstring PadName(const PadDevice& d);
void ShakePad(const std::wstring& path, int pulses);

// Every connected pad as the pads window shows it: in the order of the controllers, those without one last.
std::vector<PadRow> PadRows()
{
    std::vector<PadRow> rows;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored) continue;
        PadRow r;
        r.path = d.path;
        r.key = !d.port.empty() ? d.port : PathToInstanceId(d.path);    // what PadKey makes of the path
        r.name = PadName(d);
        r.vid = d.vid;
        r.pid = d.pid;
        r.link = d.link;
        r.playStation = d.playStation;
        r.xbox = d.xbox;
        r.triggerMotors = d.triggerMotors;
        r.battery = d.battery;
        r.firmware = d.firmware;
        forward::Info radio;
        if (d.playStation && d.link == PadLink::Bluetooth && forward::Lookup(d.path, radio)) {
            r.forwarded = radio.sending;
            // While it works there is nothing to say.
            r.radioNote = radio.state == forward::Info::Forwarding ? L"" : forward::StateText(radio);
            r.radioTrouble = radio.state == forward::Info::Unknown || radio.state == forward::Info::NoAccess || radio.state == forward::Info::Failed;
        }
        for (int n = 1; n <= 8; n++)
            if (GuidEq(g->cur.hid[n].guid, d.instance)) r.seat = n;
        rows.push_back(r);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const PadRow& a, const PadRow& b) { return (a.seat ? a.seat : 9) < (b.seat ? b.seat : 9); });
    return rows;
}

// What is known about the pads and what is set for them, in a window that stays open beside this one.
void ShowPadsWindow()
{
    PadsHost host;
    host.inst = g->inst;
    host.owner = g->hwnd;
    host.dark = g->dark;
    host.fontFamily = g->fontFamily;
    host.cfg = &g->cfg;
    host.pads = PadRows;
    host.changed = []() {
        g->cfg.Save();
        ApplyVibration();
        ApplyUnlock();
        UpdateGame();
        Repaint();
    };
    host.shake = [](const std::wstring& path) { ShakePad(path, 1); };
    ShowPads(host);
}

void StartReleaseCheck(bool asked);
void ShowReleasePage();

void Activate(int id)
{
    if (!Enabled(id)) return;
    static const struct { int id; const wchar_t* name; } kNames[] = {
        { E_UPDATE, L"更新所有手柄" }, { E_UP, L"上移" }, { E_DOWN, L"下移" }, { E_APPLY, L"应用" },
        { E_KBD, L"开关:1号控制器留空" }, { E_AUTOAPPLY, L"开关:自动应用" }, { E_VERSION, L"版本" },
        { E_KEYS, L"按键" }, { E_SETTINGS, L"游戏设置" }, { E_SYSTEM, L"系统设置" }, { E_PLAYERS, L"玩家资料" }, { E_HELP, L"快捷键" },
        { E_PADS, L"手柄" },
    };
    for (const auto& n : kNames)
        if (n.id == id) Log(L"点击: %s（选中的位置=%d）", n.name, g->selected);

    switch (id) {
    case E_UPDATE: DoAssign(AssignRequest::Update); break;
    case E_UP: MoveSlot(g->selected, -1); break;
    case E_DOWN: MoveSlot(g->selected, +1); break;
    case E_APPLY: ApplyNow(); break;
    case E_KEYS: ShowOptions(true); break;
    case E_SETTINGS: ShowOptions(false); break;
    case E_SYSTEM: ShowSystem(); break;
    case E_PLAYERS: ShowPlayers(); break;
    case E_PADS: ShowPadsWindow(); break;
    case E_HELP: {
        HelpHost host;
        host.inst = g->inst;
        host.owner = g->hwnd;
        host.dark = g->dark;
        host.fontFamily = g->fontFamily;
        host.holdRefresh = g->cfg.holdRefresh;
        ShowShortcuts(host);
        break;
    }
    case E_KBD:
    case E_AUTOAPPLY:
        if (id == E_KBD) g->cfg.keyboardFirst = !g->cfg.keyboardFirst;
        if (id == E_AUTOAPPLY) g->cfg.live = !g->cfg.live;
        g->cfg.Save();
        Repaint();
        break;
    case E_VERSION:
        // With a newer release known the text is the way to its page; otherwise it looks whether there is one.
        if (g->hasNewer) ShowReleasePage();
        else StartReleaseCheck(true);
        break;
    }
}

// ---------------------------------------------------------------- drawing

void DrawButton(Canvas& c, const Rc& r, const std::wstring& text, bool primary, bool enabled, bool hot, bool down)
{
    const Theme& t = c.t;
    hot = hot && enabled;
    down = down && hot;
    if (primary && enabled) {
        c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.primaryDown : hot ? t.primaryHover : t.primary);
        c.Text(text, r.x, r.y, r.w, r.h, t.onPrimary, Canvas::Center, true);
    } else {
        c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
        c.Stroke(r.x, r.y, r.w, r.h, 8, t.line);
        c.Text(text, r.x, r.y, r.w, r.h, enabled ? t.text : t.mute, Canvas::Center);
    }
}

void DrawSwitch(Canvas& c, const Rc& r, const std::wstring& label, bool on)
{
    c.Toggle(r.x, r.y + 4, on);
    c.Text(label, r.x + 44, r.y, r.w - 44, r.h, c.t.text);
}

// A button with a second line in small print that says what is behind it.
void DrawEntry(Canvas& c, const Rc& r, const wchar_t* title, const wchar_t* inside, bool enabled, bool hot, bool down)
{
    const Theme& t = c.t;
    hot = hot && enabled;
    down = down && hot;
    c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(r.x, r.y, r.w, r.h, 8, t.line);
    c.Text(title, r.x + 12, r.y + 5, r.w - 18, 20, enabled ? t.text : t.mute);
    c.Text(inside, r.x + 12, r.y + 24, r.w - 18, 16, t.mute, Canvas::Left, false, 8);
}

const PadDevice* PadAt(const std::wstring& path);
std::wstring PadName(const PadDevice& d);

// The press (see PadTick) that the window shows: up or down, which do one thing when let go and another when
// held on. path: only on this pad. Null when there is none.
const App::Press* HoldShown(const std::wstring* path = nullptr)
{
    for (const App::Press& p : g->presses)
        if (!p.done && p.way <= WayDown && (!path || SamePadPath(p.path, *path))) return &p;
    return nullptr;
}

// How far it is: 0 when it began, 1 when it has become a long press.
float HoldProgress(const App::Press& p)
{
    return std::min(1.0f, (float)(GetTickCount64() - p.since) / (g->cfg.holdSeconds * 1000.0f));
}

// "控制器 5 按着 LT + 选择 + 右摇杆 ↑：松开右摇杆抢占 1 号，再按 1 秒 1 号留空并重置。"
std::wstring HoldText(const App::Press& p)
{
    const PadDevice* d = PadAt(p.path);
    int seat = 0;
    for (int n = 1; d && n <= 8; n++)
        if (GuidEq(g->cur.hid[n].guid, d->instance)) seat = n;
    const std::wstring who = seat ? Fmt(L"控制器 %d", seat) : d ? L"「" + PadName(*d) + L"」" : std::wstring(L"手柄");
    const ULONGLONG total = (ULONGLONG)g->cfg.holdSeconds * 1000, done = std::min(total, GetTickCount64() - p.since);
    return Fmt(L"%s 按着 LT + 选择 + 右摇杆 %s：松开右摇杆%s，再按 %d 秒 1 号留空并重置。", who.c_str(), p.way == WayUp ? L"↑" : L"↓",
        p.way == WayUp ? L"抢占 1 号" : L"让出 1 号", (int)((total - done + 999) / 1000));
}

// The player a controller has chosen in the game, in the row r of the list: the name of the personal data, and
// after it the side - the team's short name with the colour of its kit. onColour: the row has a background.
// end: where it all has to end.
void DrawPlayer(Canvas& c, const Rc& r, const LiveGame::Players& players, int controller, bool onColour, float end)
{
    const Theme& t = c.t;
    const LiveGame::Players::Seat& seat = players.seat[controller];
    const bool chosen = seat.data >= 0;
    const std::wstring name = chosen ? seat.name : L"未选玩家";
    const float left = r.x + kPlayerOff;
    const float w = std::min(100.0f, c.TextWidth(name, false, 8.5f) + 34);
    c.Fill(left, r.y + 4, w, 20, 10, onColour ? t.card : t.badge);
    c.Person(left + 12, r.y + 14, t.sub);
    c.Text(name, left + 20, r.y + 4, w - 24, 20, chosen ? t.text : t.mute, Canvas::Left, false, 8.5f);

    float x = left + w + 9;
    if (x >= end) return;
    if (seat.side != 1 && seat.side != 2) {
        c.Text(L"未选边", x, r.y, end - x, r.h, t.mute, Canvas::Left, false, 8.5f);
        return;
    }
    const LiveGame::Players::Team& team = players.team[seat.side - 1];
    if (team.hasColour) {
        // Outlined, so that a kit in the colour of the background can be seen as well.
        c.Dot(x + 4, r.y + 14, 4.5f, Gdiplus::Color(255, team.r, team.g, team.b));
        c.Dot(x + 4, r.y + 14, 4.5f, t.mute, true);
        x += 13;
    }
    c.Text(!team.tag.empty() ? team.tag : seat.side == 1 ? L"主队" : L"客队", x, r.y, end - x, r.h, t.sub, Canvas::Left, false, 8.5f);
}

// The two bars that stand for "paused", in the colour of a warning: 10 high, their left end at x.
void DrawPauseBars(Canvas& c, float x, float cy)
{
    c.Fill(x, cy - 5, 3.2f, 10, 1, c.t.warn);
    c.Fill(x + 6.6f, cy - 5, 3.2f, 10, 1, c.t.warn);
}

// The card of the game: whether it runs and holds what is set here, "apply", and the switch that applies by itself.
void DrawGame(Canvas& c)
{
    const Theme& t = c.t;
    c.Fill(kGameCard.x, kGameCard.y, kGameCard.w, kGameCard.h, 10, t.card);
    c.Stroke(kGameCard.x, kGameCard.y, kGameCard.w, kGameCard.h, 10, t.line);
    const float left = kGameCard.x + 34, top = kGameCard.y, height = kGameCard.h;
    c.Dot(kGameCard.x + 20, top + height / 2, 5, g->gameDot == DotOk ? t.live : g->gameDot == DotWarn ? t.warn : t.mute);
    const float titleWidth = c.TextWidth(g->gameTitle, true);
    c.Text(g->gameTitle, left, top, titleWidth + 12, height, t.text, Canvas::Left, true);
    const float detailX = left + titleWidth + 14;
    c.Text(g->gameDetail, detailX, top, kApply.x - 8 - detailX, height, t.sub);
    DrawButton(c, kApply, L"应用", false, g->canApply, g->hover == E_APPLY, g->pressed == E_APPLY);
    c.Toggle(kAutoApply.x + 4, kAutoApply.y + 5, g->cfg.live);
    c.Text(L"自动应用", kAutoApply.x + 48, kAutoApply.y, kAutoApply.w - 48, kAutoApply.h, t.text);
}

void PaintMain(HDC dc)
{
    Canvas c(dc, g->dpi, ThemeFor(g->dark), g->fontFamily);
    const Theme& t = c.t;
    c.Fill(0, 0, kClientW, kClientH, 0, t.win);
    DrawGame(c);

    // the eight controllers
    c.Fill(kListCard.x, kListCard.y, kListCard.w, kListCard.h, 10, t.card);
    c.Stroke(kListCard.x, kListCard.y, kListCard.w, kListCard.h, 10, t.line);
    // (Above them, in the same card, what is done about the seats: drawn further down.)
    c.Fill(kListCard.x + 12, kRowsTop - 5.5f, kListCard.w - 24, 1, 0, t.line);
    for (int n = 1; n <= 8; n++) {
        const Rc r = RowRect(n);
        // where things stand in the row
        const float numberX = r.x + 10, nameX = r.x + 44, playerX = r.x + kPlayerOff;
        const float stateDot = r.x + r.w - kStateOff, stateX = stateDot + 12, rowEnd = r.x + r.w - 2;
        const PadLabel& label = g->slotLabel[n - 1];
        const bool empty = GuidIsNull(g->cur.hid[n].guid);
        const bool on = !empty && label.attached, live = on && label.active, away = !empty && !label.attached;
        const bool selected = g->selected == n;
        if (live) c.Fill(r.x, r.y, r.w, r.h, 7, t.liveBg);
        else if (selected) c.Fill(r.x, r.y, r.w, r.h, 7, t.sel);
        else if (g->hover == n) c.Fill(r.x, r.y, r.w, r.h, 7, t.hover);
        if (selected) c.Fill(r.x, r.y + 6, 3, 16, 1.5f, live ? t.live : t.primary);

        const std::wstring number = Fmt(L"%d", n);
        if (live) {
            c.Fill(numberX, r.y + 3, 22, 22, 6, t.live);
            c.Text(number, numberX, r.y + 3, 22, 22, t.onLive, Canvas::Center, true, 8.5f);
        } else if (on) {
            // The badge colour is close to that of a selected row, where the badge takes the card colour instead.
            c.Fill(numberX, r.y + 3, 22, 22, 6, selected ? t.card : t.badge);
            c.Text(number, numberX, r.y + 3, 22, 22, t.badgeText, Canvas::Center, true, 8.5f);
        } else {
            if (selected) c.Fill(numberX, r.y + 3, 22, 22, 6, t.card);
            c.Stroke(numberX, r.y + 3, 22, 22, 6, t.line);
            c.Text(number, numberX, r.y + 3, 22, 22, t.mute, Canvas::Center, false, 8.5f);
        }

        // Who plays on this controller in the game - also on one without a pad when it is on a side: the keyboard
        // is a player too.
        const bool played = Played(n);
        if (played) DrawPlayer(c, r, g->players, n - 1, live || selected, stateDot - 8);
        const float nameEnd = played ? playerX - 6 : stateDot - 10;         // where the name has to end
        // The player who paused the match: the pause menu waits for him alone. Where the dot of the pad's state
        // stands, his row has two bars, and the words say "paused" unless they show what is held.
        const bool paused = g->gameReady && g->pause.paused && g->pause.by == n - 1;
        const auto mark = [&](float radius, Gdiplus::Color colour, bool hollow) {
            if (paused) DrawPauseBars(c, stateDot - 4.9f, r.y + 14);
            else c.Dot(stateDot, r.y + 14, radius, colour, hollow);
        };

        if (empty) {
            const bool keyboard = n == 1 && g->cfg.keyboardFirst;
            if (keyboard) c.Text(L"留空 · 键盘玩家", nameX, r.y, nameEnd - nameX, r.h, t.mute);
            if (paused) {
                mark(0, t.warn, false);
                c.Text(L"暂停中", stateX, r.y, rowEnd - stateX, r.h, t.warn);
            } else if (!keyboard) {
                c.Text(g->bench.empty() ? L"空" : L"空 · 按键入座", stateX, r.y, rowEnd - stateX, r.h, t.mute);
            }
            continue;
        }
        const PadDevice* pad = on ? g->input.Find(g->cur.hid[n].guid) : nullptr;
        // The colour this controller's cursor has in the game: a short line under its number.
        if (on) {
            const uint32_t rgb = kCursorColours[n - 1];
            c.Fill(numberX + 4, r.y + 21, 14, 2.4f, 1.2f, Gdiplus::Color(255, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb));
        }
        // The pad's name and, after it, how it is connected.
        const std::wstring name = ShortName(label.name);
        const wchar_t* link = pad ? LinkName(pad->link) : L"";
        const float tag = *link ? c.TextWidth(link, false, 7.5f) + 11 + 6 : 0;
        // (Text is drawn with some room at both ends, which the measured width does not have.)
        const float nameWidth = std::min(c.TextWidth(name) + 10, nameEnd - nameX - tag);
        c.Text(name, nameX, r.y, nameWidth, r.h, live ? t.liveText : away ? t.sub : t.text);
        if (*link) DrawPadTag(c, nameX + nameWidth, r.y + 14, link, pad->link == PadLink::Bluetooth ? t.text : t.sub);
        // Its battery at the right end, when the pad tells; the state ends before that.
        const float stateEnd = pad && pad->battery.kind != PadBattery::None ? DrawPadBattery(c, rowEnd - 2, r.y + 14, pad->battery) - 6 : rowEnd;

        const std::vector<KeyCap>& keys = g->slotKeys[n - 1];
        if (live && !keys.empty()) {
            // What is held, a key cap each: filled for a function of the game, hollow for a control that no
            // function uses. What does not fit is counted at the end.
            mark(4, t.live, false);
            float x = stateX;
            for (size_t i = 0; i < keys.size(); i++) {
                const float w = std::max(20.0f, c.TextWidth(keys[i].text, !keys[i].free, 8) + 12);
                // Room for the count is kept free, except by the last one.
                if (x + w > (i + 1 == keys.size() ? stateEnd : stateEnd - 22)) {
                    c.Text(Fmt(L"+%d", (int)(keys.size() - i)), x, r.y, 30, r.h, t.liveText, Canvas::Left, true, 8);
                    break;
                }
                if (keys[i].free) {
                    c.Stroke(x, r.y + 4, w, 20, 5, t.live);
                    c.Text(keys[i].text, x, r.y + 4, w, 20, t.liveText, Canvas::Center, false, 8);
                } else {
                    c.Fill(x, r.y + 4, w, 20, 5, t.live);
                    c.Text(keys[i].text, x, r.y + 4, w, 20, t.onLive, Canvas::Center, true, 8);
                }
                x += w + 4;
            }
        } else if (live) {
            // Something is away from rest, but not far enough to count as held.
            mark(4, t.live, false);
            c.Text(paused ? L"暂停中" : L"有输入", stateX, r.y, stateEnd - stateX, r.h, paused ? t.warn : t.liveText);
        } else if (on) {
            mark(4, t.sub, false);
            c.Text(paused ? L"暂停中" : label.ignored ? L"已连接（虚拟）" : L"已连接", stateX, r.y, stateEnd - stateX, r.h, paused ? t.warn : t.sub);
        } else {
            mark(3.6f, t.mute, true);
            c.Text(paused ? L"暂停中 · 已断开" : L"已断开，位置保留", stateX, r.y, stateEnd - stateX, r.h, paused ? t.warn : t.mute);
        }
        // A long press that is under way on this pad: a line along the bottom of its row fills up until it takes effect.
        if (const App::Press* hold = pad ? HoldShown(&pad->path) : nullptr) c.Fill(r.x + 8, r.y + 25, (r.w - 16) * HoldProgress(*hold), 2, 1, t.live);
    }

    // what is done about the seats
    DrawButton(c, kUpdate, L"更新所有手柄", true, true, g->hover == E_UPDATE, g->pressed == E_UPDATE);
    const struct { const Rc& r; int id; bool up; } arrows[] = { { kUp, E_UP, true }, { kDown, E_DOWN, false } };
    for (const auto& a : arrows) {
        const bool enabled = Enabled(a.id);
        DrawButton(c, a.r, L"", false, enabled, g->hover == a.id, g->pressed == a.id);
        c.Chevron(a.r.x + a.r.w / 2, a.r.y + a.r.h / 2, a.up, enabled ? t.glyph : t.mute);
    }
    DrawButton(c, kKeys, L"按键…", false, Enabled(E_KEYS), g->hover == E_KEYS, g->pressed == E_KEYS);
    DrawSwitch(c, kKbd, L"1 号留空（键盘玩家）", g->cfg.keyboardFirst);

    // the ways into the other windows
    static const struct { const wchar_t* title; const wchar_t* inside; } kEntryText[kEntries] = {
        { L"手柄…", L"震动 · 灯光" },
        { L"游戏设置…", L"显示 · 键盘" },
        { L"系统设置…", L"画面 · 镜头" },
        { L"玩家资料…", L"32 套数据" },
        { L"快捷键…", L"手柄上操作" },
    };
    for (int i = 0; i < kEntries; i++) {
        const int id = E_PADS + i;
        DrawEntry(c, EntryRect(i), kEntryText[i].title, kEntryText[i].inside, Enabled(id), g->hover == id, g->pressed == id);
    }

    // What happened last - or, while a player holds up or down with LT and "back", what comes of letting go and of holding on.
    const App::Press* hold = HoldShown();
    c.Text(hold ? HoldText(*hold) : g->status, kStatus.x, kStatus.y, kStatus.w, kStatus.h, t.sub, Canvas::Left, false, 9, true);

    // The program's version in the corner. A click looks for a newer release; when one is out, the text says so
    // and the click opens its page.
    std::wstring version = L"版本 " APP_VERSION L" · 检查新版本";
    if (g->hasNewer) version = Fmt(L"有新版本 %s · 打开下载页", VersionText(g->newer).c_str());
    else if (g->releaseBusy && g->releaseAsked) version = L"正在检查新版本…";
    const bool hot = g->hover == E_VERSION;
    const float width = c.TextWidth(version, g->hasNewer, 8.5f) + 8;
    g->versionLink = { kFooter.x + kFooter.w - width, kFooter.y, width, kFooter.h };
    c.Text(version, g->versionLink.x, kFooter.y, width, kFooter.h, g->hasNewer ? (hot ? t.primaryHover : t.primary) : hot ? t.text : t.mute,
        Canvas::Right, g->hasNewer, 8.5f);
}

// Draws into a memory bitmap and copies it over in one go, so nothing flickers.
void PaintWindow(HWND hwnd, void (*paint)(HDC))
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bitmap);
    paint(mem);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

void ApplyTheme()
{
    g->dark = g->cfg.theme == Config::Dark || (g->cfg.theme == Config::Auto && SystemUsesDarkMode());
    ShortcutsTheme(g->dark);
    SystemSettingsTheme(g->dark);
    PlayerDataTheme(g->dark);
    PadsTheme(g->dark);
    if (g->hwnd) {
        ApplyTitleBar(g->hwnd, ThemeFor(g->dark));
        Repaint();
    }
}

// ---------------------------------------------------------------- pointing

int HitMain(float x, float y)
{
    for (int n = 1; n <= 8; n++)
        if (RowRect(n).Has(x, y)) return n;
    const struct { const Rc& r; int id; } parts[] = {
        { kUpdate, E_UPDATE }, { kUp, E_UP }, { kDown, E_DOWN }, { kKbd, E_KBD },
        { kApply, E_APPLY }, { kAutoApply, E_AUTOAPPLY }, { kKeys, E_KEYS },
    };
    for (const auto& p : parts)
        if (p.r.Has(x, y)) return p.id;
    for (int i = 0; i < kEntries; i++)
        if (EntryRect(i).Has(x, y)) return E_PADS + i;
    if (g->versionLink.Has(x, y)) return E_VERSION;
    return E_NONE;
}

// Mouse handling: hover, press, and "clicked" when released over what was pressed.
// Returns the element that was clicked, E_NONE otherwise.
int Pointer(HWND hwnd, UINT msg, LPARAM lp, int (*hit)(float, float), int& hover, int& pressed, bool& tracking)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / g->dpi, y = GET_Y_LPARAM(lp) * 96.0f / g->dpi;
    int clicked = E_NONE;
    const int before = hover, beforePressed = pressed;
    switch (msg) {
    case WM_MOUSEMOVE:
        hover = hit(x, y);
        if (!tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        hover = E_NONE;
        tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        hover = pressed = hit(x, y);
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
        hover = hit(x, y);
        if (pressed && hover == pressed) clicked = pressed;
        pressed = E_NONE;
        if (GetCapture() == hwnd) ReleaseCapture();
        break;
    }
    if (hover != before || pressed != beforePressed) InvalidateRect(hwnd, nullptr, FALSE);
    return clicked;
}

// ---------------------------------------------------------------- notification area

std::wstring TrayTip()
{
    std::wstring tip = kTitle;
    if (g->hasNewer) tip += Fmt(L"（有新版本 %s）", VersionText(g->newer).c_str());
    return tip;
}

void TrayAdd()
{
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof nid;
    nid.hWnd = g->hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g->smallIcon;
    wcscpy_s(nid.szTip, TrayTip().c_str());
    Shell_NotifyIconW(NIM_ADD, &nid);
    g->inTray = true;
}

// Brings the text of the icon up to date (it says when a newer release is out).
void TrayRefresh()
{
    if (!g->inTray) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof nid;
    nid.hWnd = g->hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    wcscpy_s(nid.szTip, TrayTip().c_str());
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayRemove()
{
    if (!g->inTray) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof nid;
    nid.hWnd = g->hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g->inTray = false;
}

void ShowFromTray()
{
    ShowWindow(g->hwnd, SW_SHOW);
    ShowWindow(g->hwnd, SW_RESTORE);
    SetForegroundWindow(g->hwnd);
    TrayRemove();
}

void TrayMenu()
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_TRAY_OPEN, L"打开");
    AppendMenuW(menu, MF_STRING, IDM_TRAY_HELP, L"快捷键…");
    if (g->hasNewer)
        AppendMenuW(menu, MF_STRING, IDM_TRAY_RELEASE, Fmt(L"有新版本 %s，打开下载页", VersionText(g->newer).c_str()).c_str());
    AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"退出");
    SetMenuDefaultItem(menu, IDM_TRAY_OPEN, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g->hwnd);       // or the menu would not close when clicking elsewhere
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g->hwnd, nullptr);
    DestroyMenu(menu);
}

// ---------------------------------------------------------------- a newer release of the program

DWORD WINAPI ReleaseThread(void* window)
{
    ReleaseCheck* r = new ReleaseCheck(CheckRelease());
    if (!PostMessageW((HWND)window, WM_APP_RELEASE, 0, (LPARAM)r)) delete r;       // the window is gone
    return 0;
}

// Looks on GitHub for a newer release. That is done in a thread of its own: the answer can take seconds, and
// this thread has a game to look after. asked: the user clicked for it and is told the outcome.
void StartReleaseCheck(bool asked)
{
    if (!g->releaseBusy) {
        HANDLE thread = CreateThread(nullptr, 0, ReleaseThread, g->hwnd, 0, nullptr);
        if (!thread) {
            if (g->cfg.checkRelease) SetTimer(g->hwnd, T_RELEASE, kReleaseRetry, nullptr);      // the timer was stopped for this look
            return;
        }
        CloseHandle(thread);
        g->releaseBusy = true;
        Log(L"检查新版本: 开始（%s）", asked ? L"点击" : L"自动");
    }
    g->releaseAsked = g->releaseAsked || asked;
    Repaint();
}

void OnReleaseChecked(ReleaseCheck* r)
{
    const bool asked = g->releaseAsked;
    g->releaseBusy = g->releaseAsked = false;
    UINT next = kReleaseDaily;
    if (r->result == ReleaseCheck::Failed) {
        Log(L"检查新版本: 没有查到（%s）", r->error.c_str());
        if (++g->releaseFails <= 3) next = kReleaseRetry;
        if (asked) SetStatus(L"没有查到新版本的信息：" + r->error + L"。");
    } else {
        const std::wstring latest = VersionText(r->latest);
        const bool newer = r->result == ReleaseCheck::Newer;
        const bool news = newer && (!g->hasNewer || CompareVersion(r->latest, g->newer) != 0);
        Log(L"检查新版本: GitHub 上最新的是 %s，本程序是 %s", latest.c_str(), APP_VERSION);
        g->releaseFails = 0;
        g->hasNewer = newer;
        g->newer = r->latest;
        // Kept for the next start: GitHub is not always within reach, and one answer is enough to keep saying it.
        const std::wstring seen = newer ? latest : L"";
        if (g->cfg.newerSeen != seen) {
            g->cfg.newerSeen = seen;
            g->cfg.Save();
        }
        if (newer && (asked || news)) SetStatus(Fmt(L"有新版本 %s（现在用的是 %s），点右下角打开下载页。", latest.c_str(), APP_VERSION));
        else if (asked) SetStatus(Fmt(L"已经是最新版本（%s）。", APP_VERSION));
        TrayRefresh();
    }
    if (g->cfg.checkRelease) SetTimer(g->hwnd, T_RELEASE, next, nullptr);
    Repaint();
    delete r;
}

void ShowReleasePage()
{
    const bool opened = OpenReleasePage();
    Log(L"打开下载页: %s（%s）", kReleasePage, opened ? L"已交给浏览器" : L"没有打开");
    if (!opened) SetStatus(std::wstring(L"浏览器没有打开。下载页的地址是 ") + kReleasePage);
}

// ---------------------------------------------------------------- "press to take a seat"
//
// A round of it empties the controllers and lets the pads back in as their players press something, in that
// order. It is how more players than controllers take turns, and how a seat is taken back from a pad whose
// player is gone. A round starts when "update all pads" finds more pads than controllers, and when a player asks
// for new seats on a pad (see "asked for on a pad" below) while there are more pads than controllers. A pad that
// asked to leave controller 1 to the keyboard keeps going on the first controller; every other connected pad
// waits until it is used.
// For a running game, emptying the controllers is the full re-apply: side selections are reset, a match is
// interrupted. The pads that come back afterwards take free controllers, which disturbs nobody.

const int kSlotLT = 4, kSlotBack = 9, kSlotStick = 20;  // button slots of settings.dat: LT, "back", the right stick up (then down, left, right)

const PadDevice* PadAt(const std::wstring& path)
{
    for (const PadDevice& d : g->input.Devices())
        if (SamePadPath(d.path, path)) return &d;
    return nullptr;
}

std::wstring PadName(const PadDevice& d)
{
    return ShortName(DescribePad(d.instance, g->input.Devices(), g->roster, g->cfg).name);
}

// To be called when the set of waiting pads changed.
void BenchChanged()
{
    // While pads wait, a table without pads means that nobody has a controller.
    g->live.KeepEmptySeats(!g->bench.empty());
    if (g->bench.empty()) g->roundFrom = 0;
    Repaint();
}

// Takes the pads off the bench that are gone, and those that sit on a controller by now.
void TidyBench()
{
    const size_t before = g->bench.size();
    for (size_t i = g->bench.size(); i-- > 0;) {
        const PadDevice* d = PadAt(g->bench[i].path);
        bool drop = d && Seated(*d);
        if (!d) {
            // Not on the list. Gone it is when Windows no longer has its device interface.
            HANDLE h = CreateFileW(g->bench[i].path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            const DWORD error = GetLastError();
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            else drop = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }
        if (drop) g->bench.erase(g->bench.begin() + i);
    }
    if (g->bench.size() != before) BenchChanged();
}

// ---- a sign for the players, who do not look at this window: their pad shakes

// One pad's motors for a sign that this window gives itself.
void BuzzSet(const App::Buzz& b, bool on)
{
    if (b.ps5) b.ps5->Vibrate(on ? 150 : 0, on ? 150 : 0);
    else XusbVibrate(b.pad, on ? 150 : 0, on ? 150 : 0);
}

void BuzzEnd(const App::Buzz& b)
{
    if (b.ps5) delete b.ps5;        // what was sent last still reaches the pad before it is closed
    else CloseHandle(b.pad);
}

void BuzzTick()
{
    for (size_t i = g->buzzing.size(); i-- > 0;) {
        App::Buzz& b = g->buzzing[i];
        b.steps--;
        BuzzSet(b, b.steps > 0 && b.steps % 2 == 1);
        if (b.steps > 0) continue;
        BuzzEnd(b);
        g->buzzing.erase(g->buzzing.begin() + i);
    }
    if (g->buzzing.empty()) KillTimer(g->hwnd, T_BUZZ);
}

// Short pulses on one pad: an Xbox-type pad, or a PS5 pad on a cable. While the vibration thread holds the pad
// (it sits on a controller of the running game) the thread does it: a pad takes its reports from one sender.
// Otherwise it is done from here.
void ShakePad(const std::wstring& path, int pulses)
{
    if (path.empty() || pulses < 1) return;
    if (g->rumble.Pulse(path, pulses)) return;
    for (const App::Buzz& b : g->buzzing)
        if (b.ps5 && SamePadPath(b.path, path)) return;     // a sign is under way on this PS5 pad: one sender
    App::Buzz b = { INVALID_HANDLE_VALUE, nullptr, 2 * pulses - 1, path };
    b.pad = XusbOpen(XusbInterfaceOf(path));
    if (b.pad == INVALID_HANDLE_VALUE) {
        const PadDevice* d = PadAt(path);
        if (!d || !d->playStation || d->link == PadLink::Bluetooth) return;     // nothing that can be shaken
        b.ps5 = new ds5::Pad;
        if (!b.ps5->Open(path) || !b.ps5->CanSend()) {
            delete b.ps5;
            return;
        }
    }
    BuzzSet(b, true);
    g->buzzing.push_back(b);
    SetTimer(g->hwnd, T_BUZZ, 160, nullptr);
}

// The same as a sign to the players; none is given when vibration is switched off.
void BuzzPad(const std::wstring& path, int pulses)
{
    if (g->cfg.vibration != Config::VibrationOff) ShakePad(path, pulses);
}

void StopBuzz()
{
    for (const App::Buzz& b : g->buzzing) {
        BuzzSet(b, false);
        BuzzEnd(b);
    }
    g->buzzing.clear();
}

// ---- a round

// first: the pad whose player asked for the round and takes the first controller. Null when nobody does: then
// all controllers are empty until somebody presses something.
// from: the first controller of the round, 0 = what the option says. keys: what was held on the pad when the
// round was asked for on one (for the message), empty when it was asked for in the window.
void StartSeatRound(const PadDevice* first, int from, const wchar_t* keys)
{
    if (g->optionsOpen) return;
    if (!from) from = From();
    const std::vector<PadDevice>& pads = g->input.Devices();
    AssignRequest rq;
    rq.op = first ? AssignRequest::Ordered : AssignRequest::Clear;
    rq.from = from;
    rq.seats = &g->seats;
    if (first) rq.order.push_back(first->instance);

    // Everybody else waits, with the buttons they have.
    std::vector<App::Waiting> bench;
    int connected = 0;
    for (const PadDevice& d : pads) {
        if (d.ignored || d.path.empty()) continue;
        connected++;
        App::Waiting w;
        w.path = d.path;
        w.presses = d.presses;
        if (const App::Waiting* was = Benched(d)) memcpy(w.rules, was->rules, sizeof w.rules);
        else RulesFor(d, g->cur, g->roster, &g->seats, w.rules);
        if (first && SamePadPath(d.path, first->path)) {
            AssignRequest::Carried c;
            c.path = w.path;
            memcpy(c.rules, w.rules, sizeof c.rules);
            rq.carried.push_back(c);
        } else {
            bench.push_back(w);
        }
    }
    SettingsData next;
    const AssignResult r = BuildAssignment(g->cur, pads, g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        return;
    }
    std::wstring what;
    if (first)
        what = Fmt(L"「%s」按住了 %s：座位已清空，%s它坐控制器 %d。其他手柄按任意键入座，先按的坐前面。", PadName(*first).c_str(), keys,
            from > 1 ? L"1 号留给键盘，" : L"", from);
    else what = Fmt(L"连着 %d 个手柄，位置只有 %d 个：座位已清空，按任意键入座，先按的坐前面。", connected, 8 - from + 1);
    Log(L"按键入座: 开始一轮（%s），从控制器 %d 排起，%d 只手柄等着按键", first ? L"手柄上要求" : L"没有带头的手柄", from, (int)bench.size());
    g->bench.swap(bench);
    g->roundFrom = from != From() ? from : 0;
    BenchChanged();
    Commit(next, what, false, false);
    // A round that was asked for in the window is told to the players by their pads, which shake twice. What is
    // asked for on a pad is not answered that way (the user wants no pad to shake for a shortcut).
    if (keys && *keys) return;
    for (const PadDevice& d : g->input.Devices())
        if (!d.ignored) BuzzPad(d.path, 2);
}

// True when a pad that presses now would find a controller: an empty one, or one held for a pad that is not connected.
bool SeatFree()
{
    for (int n = RoundFrom(); n <= 8; n++)
        if (GuidIsNull(g->cur.hid[n].guid) || !g->input.Find(g->cur.hid[n].guid)) return true;
    return false;
}

// Looks whether a waiting pad was used, and seats it.
void BenchTick()
{
    for (size_t i = 0; i < g->bench.size(); i++) {
        App::Waiting& w = g->bench[i];
        const PadDevice* d = PadAt(w.path);
        if (!d || d->presses == w.presses) continue;
        const bool pressed = d->presses > w.presses;
        w.presses = d->presses;
        if (!pressed) continue;     // the counter began anew
        const std::wstring name = PadName(*d);
        if (!SeatFree()) {
            const std::wstring full = Fmt(L"位置已满，「%s」按了键也没有入座。%s", name.c_str(),
                !g->cfg.holdRefresh ? L"点「更新所有手柄」，大家重新入座。" :
                RoundFrom() > 1 ? Fmt(L"按住 LT + 选择 + 右摇杆 ↑ %d 秒，大家重新入座。", g->cfg.holdSeconds).c_str() :
                                  L"按住 LT + 选择，右摇杆往下推一下再松开，大家重新入座。");
            if (g->status != full) SetStatus(full);
            continue;
        }
        AssignRequest rq;
        rq.op = AssignRequest::Add;
        rq.from = RoundFrom();
        rq.seats = &g->seats;
        AssignRequest::Carried c;
        c.path = w.path;
        memcpy(c.rules, w.rules, sizeof c.rules);
        rq.carried.push_back(c);
        for (const App::Waiting& other : g->bench) {
            const PadDevice* o = &other == &w ? nullptr : PadAt(other.path);
            if (o) rq.waiting.push_back(o->instance);
        }
        const GUID guid = d->instance;
        const std::wstring path = d->path;
        SettingsData next;
        const AssignResult r = BuildAssignment(g->cur, g->input.Devices(), g->roster, g->cfg, rq, next);
        int seat = 0;
        for (int n = 1; r.ok && n <= 8; n++)
            if (GuidEq(next.hid[n].guid, guid)) seat = n;
        if (!seat) continue;        // no controller for it after all: it goes on waiting
        g->bench.erase(g->bench.begin() + i);
        BenchChanged();
        Log(L"按键入座: %s 按了键，坐控制器 %d；还有 %d 只等着", name.c_str(), seat, (int)g->bench.size());
        Commit(next, Fmt(L"「%s」按键入座，坐控制器 %d。", name.c_str(), seat) +
            (g->bench.empty() ? L"" : Fmt(L"还有 %d 只手柄没有按键。", (int)g->bench.size())), true, false);
        BuzzPad(path, 1);
        return;     // one pad per look: the settings are different now
    }
}

// ---------------------------------------------------------------- asked for on a pad
//
// With LT and "back" held ("select" in the game's settings, and in what this program shows), the right stick of
// any connected pad - also of one without a controller - tells this program something without anybody looking at
// its window:
//   up, let go             nobody plays with the keyboard; this pad takes controller 1
//   down, let go           nobody plays with the keyboard; this pad leaves controller 1 to another pad
//   up or down, held on    somebody plays with the keyboard: controller 1 is left empty
//   left / right, let go   the next radar colour for the home / the away team
// It has to be exactly that: LT, "back" and the one direction, and nothing else on the pad. "Let go" is the stick
// alone going back while LT and "back" are still held. Letting go of LT or "back" first, or pressing anything
// else, makes nothing come of it.
// The first three end with the game taking all its pads in again - which is also what frees a side that somebody
// chose and then left. None of them touches the option "controller 1 is left to the keyboard" of the window.
// Which controls LT, "back" and the stick are is told by the buttons each pad is set to.
// No pad shakes in answer to any of this: what came of it is in the status line and in the log.

int ConnectedPads()
{
    int connected = 0;
    for (const PadDevice& d : g->input.Devices())
        if (!d.ignored && !d.path.empty()) connected++;
    return connected;
}

// Whoever waited for a seat sits down with what is asked now, with the buttons it has.
void CarryBench(AssignRequest& rq)
{
    for (const App::Waiting& w : g->bench) {
        AssignRequest::Carried c;
        c.path = w.path;
        memcpy(c.rules, w.rules, sizeof c.rules);
        rq.carried.push_back(c);
    }
}

// The new seats go into the file and the game takes all its pads in again.
void CommitAsked(const SettingsData& next, const std::wstring& what)
{
    if (!g->bench.empty()) {
        g->bench.clear();
        BenchChanged();
    }
    Commit(next, what, true, false, true);
}

// LT, "back" and the stick up or down were held on this pad for some seconds: somebody plays with the keyboard.
// Controller 1 is left empty this time, whatever the option says - a pad that sits there moves to a free
// controller - and everybody else keeps the seat; a pad without one is given a free one. With more pads than
// controllers it takes a round of "press to take a seat".
void EmptyFirstAsked(const PadDevice& asked, const wchar_t* keys)
{
    const std::vector<PadDevice>& pads = g->input.Devices();
    const int connected = ConnectedPads();
    if (connected > 7) {
        StartSeatRound(&asked, 2, keys);
        return;
    }
    AssignRequest rq;
    rq.op = AssignRequest::Settle;
    rq.from = 2;
    rq.seats = &g->seats;
    rq.order.push_back(asked.instance);
    CarryBench(rq);
    SettingsData next;
    const AssignResult r = BuildAssignment(g->cur, pads, g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        return;
    }
    std::wstring what = Fmt(L"「%s」按住了 %s：1 号留给键盘，", PadName(asked).c_str(), keys);
    if (!r.moved) {
        what += L"它本来就空着，座位不变。";
    } else if (GuidEq(r.movedPad, asked.instance)) {
        what += Fmt(L"它自己从 1 号换到控制器 %d，其他座位不变。", r.moved);
    } else {
        const PadDevice* other = g->input.Find(r.movedPad);
        what += Fmt(L"原来在 1 号的「%s」换到控制器 %d，其他座位不变。", other ? PadName(*other).c_str() : L"手柄", r.moved);
    }
    Log(L"手柄快捷键: 连着 %d 只手柄，1 号留空：%s，让游戏重新接入所有手柄", connected, r.moved ? L"把 1 号位腾出来" : L"座位不变");
    CommitAsked(next, what);
}

// LT, "back" and the stick up on this pad: nobody plays with the keyboard, and this pad takes controller 1,
// whoever sits there and whatever the option says. The pad that sat there gets the controller this one came
// from, or a free one; when there is none, it waits like the pads of a round of "press to take a seat".
void GrabAsked(const PadDevice& asked, const wchar_t* keys)
{
    const std::vector<PadDevice>& pads = g->input.Devices();
    const int connected = ConnectedPads();
    AssignRequest rq;
    rq.op = AssignRequest::Grab;
    rq.from = RoundFrom();
    rq.seats = &g->seats;
    rq.order.push_back(asked.instance);
    // With a controller for everybody (all eight count, this pad sits on the first) nobody goes on waiting.
    const bool fits = connected <= 8;
    for (const App::Waiting& w : g->bench) {
        const PadDevice* d = PadAt(w.path);
        if (!fits && d && !GuidEq(d->instance, asked.instance)) rq.waiting.push_back(d->instance);
    }
    CarryBench(rq);
    SettingsData next;
    const AssignResult r = BuildAssignment(g->cur, pads, g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        return;
    }
    auto seatIn = [&](const GUID& guid) {
        for (int n = 1; n <= 8; n++)
            if (GuidEq(next.hid[n].guid, guid)) return n;
        return 0;
    };
    std::wstring what = Fmt(L"「%s」按了 %s：", PadName(asked).c_str(), keys);
    const PadDevice* other = GuidIsNull(r.displaced) ? nullptr : g->input.Find(r.displaced);
    if (!r.moved) {
        what += L"它本来就在控制器 1，座位不变。";
    } else if (!other) {
        what += L"它坐到控制器 1。";
    } else if (const int to = seatIn(r.displaced)) {
        what += Fmt(L"它坐到控制器 1，原来在 1 号的「%s」换到控制器 %d。", PadName(*other).c_str(), to);
    } else {
        what += Fmt(L"它坐到控制器 1，原来在 1 号的「%s」没有位置了，有空位时按任意键入座。", PadName(*other).c_str());
    }
    // Who waits from now on: with room for everybody nobody; otherwise who waited (without this pad), and the pad
    // that lost controller 1 when it found no other.
    std::vector<App::Waiting> bench;
    for (const App::Waiting& w : g->bench) {
        const PadDevice* d = PadAt(w.path);
        if (!fits && !(d && seatIn(d->instance))) bench.push_back(w);
    }
    if (other && !seatIn(r.displaced) && !other->path.empty()) {
        App::Waiting w;
        w.path = other->path;
        w.presses = other->presses;
        RulesFor(*other, g->cur, g->roster, &g->seats, w.rules);
        bench.push_back(w);
    }
    Log(L"手柄快捷键: %s 抢占控制器 1（连着 %d 只手柄，%d 只等着按键）", PadName(asked).c_str(), connected, (int)bench.size());
    g->bench.swap(bench);
    BenchChanged();
    Commit(next, what, true, false, true);
}

// LT, "back" and the stick down on this pad: nobody plays with the keyboard, and this pad does not want
// controller 1. When it sits there it changes places with the pad on the next controller. Controller 1 is not
// left empty either way, whatever the option says: when nobody sits there, the pad on the lowest controller moves
// up. With more pads than controllers everybody takes a seat anew by pressing something.
void YieldAsked(const PadDevice& asked, const wchar_t* keys)
{
    const std::vector<PadDevice>& pads = g->input.Devices();
    const int connected = ConnectedPads();
    if (connected > 8) {
        StartSeatRound(nullptr, 1, keys);
        return;
    }
    const bool wasFirst = GuidEq(g->cur.hid[1].guid, asked.instance);
    AssignRequest rq;
    rq.op = AssignRequest::Yield;
    rq.from = 1;
    rq.seats = &g->seats;
    rq.order.push_back(asked.instance);
    CarryBench(rq);
    SettingsData next;
    const AssignResult r = BuildAssignment(g->cur, pads, g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        return;
    }
    const PadDevice* heir = GuidIsNull(r.displaced) ? nullptr : g->input.Find(r.displaced);
    const std::wstring heirName = heir ? PadName(*heir) : L"手柄";
    std::wstring what = Fmt(L"「%s」按了 %s：", PadName(asked).c_str(), keys);
    if (wasFirst && r.moved > 1) what += Fmt(L"它让出 1 号，换到控制器 %d；「%s」坐到控制器 1。", r.moved, heirName.c_str());
    else if (wasFirst) what += L"没有别的手柄来接 1 号，座位不变。";
    else if (r.moved == 1) what += L"1 号空着，又没有别的手柄，它坐到控制器 1。";
    else if (heir) what += Fmt(L"1 号空着，「%s」坐到控制器 1，其他座位不变。", heirName.c_str());
    else what += L"它不在 1 号，座位不变。";
    Log(L"手柄快捷键: %s 让出控制器 1（连着 %d 只手柄）", PadName(asked).c_str(), connected);
    CommitAsked(next, what);
}

// LT, "back" and the stick left or right on this pad: the next radar colour for the home or the away team, in
// the running game. The game draws the radar from these values in every frame, so it shows at once.
void ColourAsked(const PadDevice& asked, int team, const wchar_t* keys)
{
    const std::wstring who = Fmt(L"「%s」按了 %s：", PadName(asked).c_str(), keys);
    const bool game = !g->customPath && g->gameReady;
    if (!game) {
        SetStatus(who + L"游戏没有在运行（或者现在读不到），雷达颜色没有换。");
        return;
    }
    const int colour = CycleRadarColour(g->live, team);
    if (colour < 0) {
        Log(L"雷达颜色: %s 要换%s的颜色，但游戏的系统设置读不到或写不进", PadName(asked).c_str(), team ? L"客队" : L"主队");
        SetStatus(who + L"游戏的系统设置现在读不到，雷达颜色没有换。");
        return;
    }
    Log(L"雷达颜色: %s 把%s换成了%s", PadName(asked).c_str(), team ? L"客队" : L"主队", kRadarColours[colour]);
    SetStatus(who + Fmt(L"%s的雷达颜色 = %s。", team ? L"客队" : L"主队", kRadarColours[colour]));
}

// What is held on a pad, as far as it matters here.
enum {
    HeldOther,      // something else: nothing can come of it
    HeldBase,       // LT and "back", and nothing else
    HeldCombo,      // LT, "back" and one direction of the right stick, and nothing else
};

// Tells which of these it is, by the buttons the pad is set to. way: the direction, when it is HeldCombo.
int HeldOnPad(const PadDevice& d, int& way)
{
    PadState state;
    way = WayUp;
    if (!d.active || !g->input.Last(d.instance, state)) return HeldOther;
    HidRule rules[24];
    if (const App::Waiting* w = Benched(d)) memcpy(rules, w->rules, sizeof rules);
    else RulesFor(d, g->cur, g->roster, &g->seats, rules);
    const HeldKeys held = HeldIn(rules, state, d.hasAxis);
    if (!held.slot[kSlotLT] || !held.slot[kSlotBack] || !held.free.empty()) return HeldOther;
    int ways = 0;
    for (int slot = 0; slot < 24; slot++) {
        if (!held.slot[slot] || slot == kSlotLT || slot == kSlotBack) continue;
        if (slot < kSlotStick || slot >= kSlotStick + 4) return HeldOther;     // any other control
        ways++;
        way = slot - kSlotStick;
    }
    return ways == 0 ? HeldBase : ways == 1 ? HeldCombo : HeldOther;
}

// Looks what is held on the pads, and acts on a press that was let go the right way or held long enough.
void PadTick()
{
    if (!g->cfg.holdRefresh || g->optionsOpen) {
        g->presses.clear();
        if (g->holdShown) Repaint();
        g->holdShown = false;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    std::vector<App::Press> presses;        // made anew every time: a pad that left drops out
    const PadDevice* asked = nullptr;
    int ask = AskGrab, askedWay = WayUp;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored || d.path.empty()) continue;
        const App::Press* was = nullptr;
        for (const App::Press& p : g->presses)
            if (SamePadPath(p.path, d.path)) was = &p;
        int way = WayUp;
        const int held = HeldOnPad(d, way);
        if (held == HeldCombo) {
            App::Press p;
            p.path = d.path;
            p.way = way;
            p.since = now;      // from whatever was held before: the press begins when it is exactly this
            if (was && was->way == way) p = *was;       // ... and this is the same press going on
            // Up or down, held long enough: that is the long press, and it has its way while still held.
            if (!asked && !p.done && p.way <= WayDown && now - p.since >= (ULONGLONG)g->cfg.holdSeconds * 1000) {
                asked = &d;
                ask = AskEmptyFirst;
                askedWay = p.way;
                p.done = true;
            }
            presses.push_back(p);
        } else if (held == HeldBase && was && !was->done && !asked) {
            // The stick alone was let go: the short press.
            asked = &d;
            askedWay = was->way;
            ask = was->way == WayUp ? AskGrab : was->way == WayDown ? AskYield : was->way == WayLeft ? AskHomeColour : AskAwayColour;
        }
        // Anything else - LT or "back" let go first, another control pressed - ends the press with nothing.
    }
    // One change of seats at a time, however many pads asked at the same moment: what is held on the others has to
    // be let go before it counts again.
    if (asked && ask != AskHomeColour && ask != AskAwayColour)
        for (App::Press& p : presses) p.done = true;
    g->presses.swap(presses);
    // The window shows how far a press is that can become a long one: it is drawn anew while there is one, and
    // once more when it is over.
    const bool shown = HoldShown() != nullptr;
    if (shown || g->holdShown) Repaint();
    g->holdShown = shown;
    if (!asked) return;
    static const wchar_t* const kWays[4] = { L"↑", L"↓", L"←", L"→" };
    const std::wstring keys = std::wstring(L"LT + 选择 + 右摇杆 ") + kWays[askedWay];
    Log(L"手柄快捷键: %s 上 %s %s", PadName(*asked).c_str(), keys.c_str(),
        ask == AskEmptyFirst ? Fmt(L"按住了 %d 秒", g->cfg.holdSeconds).c_str() : L"按了一下");
    switch (ask) {
    case AskGrab: GrabAsked(*asked, keys.c_str()); break;
    case AskYield: YieldAsked(*asked, keys.c_str()); break;
    case AskEmptyFirst: EmptyFirstAsked(*asked, keys.c_str()); break;
    case AskHomeColour: ColourAsked(*asked, 0, keys.c_str()); break;
    case AskAwayColour: ColourAsked(*asked, 1, keys.c_str()); break;
    }
}

// ---------------------------------------------------------------- main window

void SizeToClient(HWND hwnd, const CREATESTRUCTW* cs)
{
    RECT rc = { 0, 0, MulDiv((int)kClientW, g->dpi, 96), MulDiv((int)kClientH, g->dpi, 96) };
    AdjustWindowRectExForDpi(&rc, cs->style, FALSE, cs->dwExStyle, g->dpi);
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g && g->taskbarCreated && msg == g->taskbarCreated) {
        if (g->inTray) TrayAdd();       // Explorer restarted and lost the icon
        return 0;
    }
    switch (msg) {
    case WM_CREATE: {
        g->hwnd = hwnd;
        g->dpi = (int)GetDpiForWindow(hwnd);
        g->taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        NONCLIENTMETRICSW ncm = {};
        ncm.cbSize = sizeof ncm;
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) g->fontFamily = ncm.lfMessageFont.lfFaceName;
        g->cfg.Load();
        g->roster.Load();
        g->seats.Load();
        // A newer release that an earlier look found is shown right away, before GitHub has been asked again.
        g->hasNewer = g->cfg.checkRelease && ParseVersion(g->cfg.newerSeen, g->newer) && CompareVersion(g->newer, ThisVersion()) > 0;
        SizeToClient(hwnd, (const CREATESTRUCTW*)lp);
        ApplyTheme();

        LoadFile(true);
        std::wstring err;
        if (g->input.Init(hwnd, err)) {
            g->input.Refresh(g->cfg);
            for (const PadDevice& d : g->input.Devices()) g->roster.Seen(d);
            g->roster.Save();
        } else {
            SetStatus(err);
        }
        WatchBatteries(true);
        RefreshList(true);
        UpdateGame();
        for (const PadDevice& d : g->input.Devices()) g->deviceSignature += GuidStr(d.instance) + L"|" + d.path + L"\n";
        LogSnapshot(L"启动");
        FollowSeats();
        g->seats.Remember(g->cur, GamePads(), true);
        g->seats.Save();
        SeatNewPads();

        DEV_BROADCAST_DEVICEINTERFACE_W filter = {};
        filter.dbcc_size = sizeof filter;
        filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        filter.dbcc_classguid = kHidInterface;
        g->deviceNotify = RegisterDeviceNotificationW(hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

        SetTimer(hwnd, T_POLL, 50, nullptr);
        SetTimer(hwnd, T_GAME, 2000, nullptr);
        if (g->cfg.checkRelease) SetTimer(hwnd, T_RELEASE, kReleaseFirst, nullptr);
        ApplyVibration();
        ApplyUnlock();
        return 0;
    }
    case WM_DPICHANGED: {
        g->dpi = HIWORD(wp);
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Repaint();
        return 0;
    }
    case WM_SETTINGCHANGE:
        ApplyTheme();       // light or dark may have been switched
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintWindow(hwnd, PaintMain);
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP: {
        const int clicked = Pointer(hwnd, msg, lp, HitMain, g->hover, g->pressed, g->tracking);
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            // Pressing a row selects it; pressing the empty part of the window clears the selection.
            if (g->pressed >= 1 && g->pressed <= 8) g->selected = g->pressed;
            else if (g->pressed == E_NONE) g->selected = 0;
            Repaint();
        }
        if (clicked > 8) Activate(clicked);
        return 0;
    }
    case WM_SETCURSOR:
        // The version in the corner is a link.
        if (LOWORD(lp) == HTCLIENT && g->hover == E_VERSION) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_SIZE:
        // Minimizing puts the window into the notification area: the automatic options keep working there.
        if (wp == SIZE_MINIMIZED && !g->optionsOpen) {
            TrayAdd();
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    case WM_APP_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) ShowFromTray();
        else if (LOWORD(lp) == WM_RBUTTONUP) TrayMenu();
        return 0;
    case WM_APP_SHOW:
        ShowFromTray();
        return 0;
    case WM_APP_RELEASE:
        OnReleaseChecked((ReleaseCheck*)lp);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDM_TRAY_OPEN) ShowFromTray();
        else if (LOWORD(wp) == IDM_TRAY_RELEASE) ShowReleasePage();
        else if (LOWORD(wp) == IDM_TRAY_HELP) {
            ShowFromTray();
            Activate(E_HELP);
        } else if (LOWORD(wp) == IDM_TRAY_EXIT) DestroyWindow(hwnd);
        return 0;
    case WM_TIMER:
        if (wp == T_POLL) {
            g->input.Poll();
            RefreshList(false);
            if (++g->polls % 10 == 0) {
                UpdatePlayers();
                WatchMatch();
                WatchPause();
                WatchUnlock();
            }
            // Every five seconds: is a pad's battery due to be asked for again?
            if (g->polls % 100 == 0 && !g->enumPending) WatchBatteries(false);
            // Every second: was a PS5 pad on Bluetooth switched on or off? Windows announces neither; such a
            // pad counts as connected only while it is on, so the list is made anew.
            if (g->polls % 20 == 0 && !g->enumPending && g->input.LinkChanged()) {
                Log(L"蓝牙连接的 PS5 手柄开机或关机了：重新列一遍手柄");
                g->enumPending = true;
                SetTimer(hwnd, T_REENUM, 300, nullptr);
            }
            // Not on a list of pads that is about to be read again.
            if (!g->enumPending) {
                PadTick();
                BenchTick();
            }
        } else if (wp == T_BUZZ) {
            BuzzTick();
        } else if (wp == T_GAME) {
            // Not while the list of pads is out of date: a pad that just left would look like one the game lost.
            if (!g->enumPending) {
                UpdateGame();
                // Not while a settings window is open: what was changed there is handed over when it closes.
                if (!g->optionsOpen) SyncGame(L"定时检查", false);
            }
        } else if (wp == T_REENUM) {
            KillTimer(hwnd, T_REENUM);
            g->enumPending = false;
            Reenumerate();
        } else if (wp == T_RELEASE) {
            KillTimer(hwnd, T_RELEASE);     // set again when the answer is in
            StartReleaseCheck(false);
        }
        return 0;
    case WM_DEVICECHANGE: {
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
            const DEV_BROADCAST_HDR* hdr = (const DEV_BROADCAST_HDR*)lp;
            if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE)
                Log(L"设备%s: %s", wp == DBT_DEVICEARRIVAL ? L"接入" : L"移除", ((const DEV_BROADCAST_DEVICEINTERFACE_W*)lp)->dbcc_name);
        }
        g->enumPending = true;
        SetTimer(hwnd, T_REENUM, 600, nullptr);     // several notifications arrive per plug, handle them once
        return TRUE;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && g->fileTime != FileWriteTime(g->path)) {
            LoadFile(false);
            RefreshList(true);
            UpdateGame();
        }
        break;
    case WM_APP_JOIN:
        StartSeatRound(nullptr);
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        Log(L"窗口关闭");
        StopBuzz();
        g->unlock.Stop();
        g->rumble.Stop();
        TrayRemove();
        if (g->deviceNotify) UnregisterDeviceNotification(g->deviceNotify);
        KillTimer(hwnd, T_POLL);
        KillTimer(hwnd, T_GAME);
        KillTimer(hwnd, T_RELEASE);
        g->cfg.Save();
        g->roster.Save();
        g->input.Shutdown();
        g->hwnd = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int RunGui(HINSTANCE inst, const GuiOptions& opt)
{
    // One window at a time: a second start brings the first one forward (also out of the notification area).
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"PES2021SettingsPro.Window");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kMainClass, nullptr)) {
            PostMessageW(other, WM_APP_SHOW, 0, 0);
            if (opt.startJoin) PostMessageW(other, WM_APP_JOIN, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    GdiplusSession gdiplus;
    LogOpen(opt.startJoin ? L"窗口，直接开始一轮按键入座" : L"窗口");

    App app;
    g = &app;
    app.inst = inst;
    app.path = opt.settingsPath;
    app.customPath = opt.customPath;
    app.dark = SystemUsesDarkMode();
    app.smallIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.style = CS_DBLCLKS;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = app.smallIcon;
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kMainClass, kTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 600, 520, nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    if (opt.startJoin) PostMessageW(hwnd, WM_APP_JOIN, 0, 0);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g = nullptr;
    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
