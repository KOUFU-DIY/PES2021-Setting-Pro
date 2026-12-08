// The window: eight controllers, "update all pads", and applying the result to a running game.
// Everything in it is drawn by the program itself (see draw.h); there are no child controls.
// Every change is written to settings.dat immediately.
#include "app.h"
#include "diag.h"
#include "draw.h"
#include "log.h"
#include "mapping.h"
#include "options.h"
#include "release.h"
#include "rumble.h"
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
enum { IDM_TRAY_OPEN = 300, IDM_TRAY_EXIT, IDM_TRAY_RELEASE };
// When to look for a newer release: shortly after the start, then once a day. GitHub can be out of reach for
// a while, so a look that got no answer is repeated sooner, a few times.
const UINT kReleaseFirst = 4000, kReleaseRetry = 60 * 60 * 1000, kReleaseDaily = 24 * 60 * 60 * 1000;

// ---------------------------------------------------------------- layout (at 96 dpi)

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

const float kClientW = 560, kClientH = 474;
const Rc kListCard = { 12, 8, 536, 252 };
const Rc kUpdate = { 12, 272, 132, 34 }, kUp = { 150, 272, 34, 34 }, kDown = { 188, 272, 34, 34 };
const Rc kKeys = { 228, 272, 64, 34 };          // the buttons of the selected controller's pad, in a window of their own
// "vibration": a label and one choice of three, at the right end of the same row
const Rc kVibLabel = { 296, 272, 44, 34 }, kVib = { 348, 274, 200, 30 };
Rc VibRect(int i) { return { kVib.x + 2 + i * 66, kVib.y + 2, 64, kVib.h - 4 }; }
const Rc kAutoUpdate = { 12, 316, 196, 28 }, kKbd = { 216, 316, 200, 28 };      // switch and its label
const Rc kSettings = { 438, 314, 110, 32 };     // the game's other settings (display, keyboard, audio, online), in a window of their own
const Rc kGameCard = { 12, 356, 536, 50 }, kApply = { 330, 364, 72, 34 }, kAutoApply = { 414, 364, 128, 34 };
const Rc kStatus = { 14, 412, 532, 38 };
const Rc kFooter = { 14, 450, 532, 18 };        // the program's version at its right end, a link
Rc RowRect(int n) { return { 18, 14.0f + (n - 1) * 30, 524, 28 }; }


// Things that can be pointed at. 1..8 are the controller rows.
enum {
    E_NONE = 0, E_UPDATE = 20, E_UP, E_DOWN, E_AUTOUPDATE, E_KBD, E_APPLY, E_AUTOAPPLY, E_VERSION, E_KEYS, E_SETTINGS,
    E_VIB_OFF = 30, E_VIB_GAME, E_VIB_STRONG,       // in the order of Config::Vibration
};
enum { DotOff, DotOk, DotWarn };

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

    // what the window shows
    PadLabel slotLabel[8];
    int selected = 0;                   // controller 1..8, 0 = none
    int hover = 0, pressed = 0;
    bool tracking = false;
    std::wstring status;
    std::wstring gameTitle, gameDetail;
    int gameDot = DotOff;
    bool canApply = false;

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
    struct Hold {
        std::wstring path;
        int kind = 0;               // what the player wants (HoldReset...): told by LB and RB being down as well, or not
        ULONGLONG since = 0;        // since when LT and "select" are down on it, with LB and RB the way they are now
        bool fired = false;         // it has had its way: LT and "select" have to be let go before it can ask again
    };
    std::vector<Hold> holds;
    struct Buzz {
        HANDLE pad;                 // driver interface of a pad that is being shaken as a sign to its player
        int steps;                  // on and off, this many more times
    };
    std::vector<Buzz> buzzing;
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

// "Controller (Xbox One For Windows) #2" -> "Xbox One #2"
std::wstring ShortName(const std::wstring& name)
{
    static const wchar_t kHead[] = L"Controller (", kTail[] = L" For Windows)";
    size_t head = name.find(kHead), tail = name.find(kTail);
    if (head != 0 || tail == std::wstring::npos) return name;
    const size_t start = wcslen(kHead);
    return name.substr(start, tail - start) + name.substr(tail + wcslen(kTail));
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

void UpdateGame()
{
    std::wstring title = L"游戏未运行", detail = L"改动在启动游戏时生效";
    int dot = DotOff;
    bool canApply = false;
    if (g->customPath) {
        title = L"未连接游戏";
        detail = L"正在编辑指定的设置文件";
    } else {
        switch (g->live.Open()) {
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
                const bool synced = g->live.InSync(g->cur, g->input.Devices());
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

// full: recompute who sits where. Otherwise only the input lights are updated.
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
    CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, g->cfg.live && !g->customPath,
        rematch ? LiveGame::Full : automatic ? LiveGame::LightOnly : LiveGame::Auto, g->live, g->roster, g->input.Devices(), g->cfg);
    if (c.ok) {
        if (c.written) g->backupDone = true;
        g->cur = next;
        g->fileTime = FileWriteTime(g->path);
        g->seats.Remember(g->cur, g->input.Devices(), keepVacant);
        g->seats.Save();
        SetStatus(what + c.message);
    } else {
        SetStatus(c.message);
    }
    RefreshList(true);
    UpdateGame();
}

void StartSeatRound(const PadDevice* first, int from = 0, const wchar_t* keys = L"LT + 选择");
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
    if (g->seats.Reconcile(next, g->input.Devices(), &waiting)) Commit(next, L"同型号手柄的编号变了，已按原来的座位调整。", true, true);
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
    if (g->live.InSync(g->cur, g->input.Devices())) {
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
    LiveGame::ApplyResult r = g->live.Apply(g->cur, LiveGame::LightOnly, g->input.Devices());
    std::wstring message = DescribeLive(r, g->cur, g->input.Devices(), g->roster, g->cfg);
    LogLive(r, GetTickCount64() - start, message, g->live, g->cur, g->input.Devices());
    if (r.retryLater) g->syncTried.clear();     // the game's pads were changing just then: the next tick tries again
    else if (!message.empty()) SetStatus(message);
    UpdateGame();
}

// Connected pads without a controller: seats them when that is automatic, otherwise says that they are there.
// Returns true when the seats were changed (and with that applied).
bool SeatNewPads()
{
    const int unseated = UnseatedCount();
    if (!unseated) return false;
    if (!g->cfg.autoAdd) {
        SetStatus(Fmt(L"有 %d 个新手柄，点「更新所有手柄」入座。", unseated));
        return false;
    }
    Log(L"自动更新: 有 %d 个手柄没有入座", unseated);
    DoAssign(AssignRequest::Add);       // seats what fits; says so when the controllers are full
    return true;
}

void TidyBench();

void Reenumerate()
{
    g->input.Refresh(g->cfg);
    for (const PadDevice& d : g->input.Devices()) g->roster.Seen(d);
    g->roster.Save();
    RefreshList(true);
    LogDevicesIfChanged();
    FollowSeats();
    // Who sits where is kept by device path. A pad that came back as a new device instance takes its controller
    // over without the settings changing, so the record is brought up to date here and not only after a write.
    g->seats.Remember(g->cur, g->input.Devices(), true);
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
            g->seats.Remember(g->cur, g->input.Devices(), true);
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
        CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, false, LiveGame::Auto, g->live, g->roster, g->input.Devices(), g->cfg);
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
    const bool synced = g->live.Open() == LiveGame::Ready && g->live.InSync(g->cur, g->input.Devices());
    Log(L"应用: %s", synced ? L"已经一致，让游戏重新匹配所有手柄" : L"有改动未应用");
    const ULONGLONG start = GetTickCount64();
    LiveGame::ApplyResult r = g->live.Apply(g->cur, synced ? LiveGame::Full : LiveGame::Auto, g->input.Devices());
    std::wstring message = DescribeLive(r, g->cur, g->input.Devices(), g->roster, g->cfg);
    LogLive(r, GetTickCount64() - start, message, g->live, g->cur, g->input.Devices());
    SetStatus(message.empty() ? L"游戏没有在运行，改动会在下次启动游戏时生效。" : message);
    UpdateGame();
}

// Starts, stops or re-tunes the vibration forwarding to what the option says.
void ApplyVibration()
{
    if (g->customPath || g->cfg.vibration == Config::VibrationOff) {
        g->rumble.Stop();
        return;
    }
    g->rumble.Start(g->cfg.vibration == Config::VibrationStrong ? RumbleBridge::Strong : RumbleBridge::Game, g->cfg.triggerPercent);
}

// ---------------------------------------------------------------- the windows for the other settings (options.h)

// A change made in one of those windows goes into the file at once. A running game is left alone here: the part
// of it that the game can take without a restart is handed over when the window closes (see ShowOptions).
bool EditSettings(const std::function<void(SettingsData&)>& change)
{
    SettingsData next = g->cur;
    change(next);
    CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, false, LiveGame::Auto, g->live, g->roster, g->input.Devices(), g->cfg);
    if (!c.ok) {
        SetStatus(c.message);
        return false;
    }
    if (c.written) g->backupDone = true;
    g->cur = next;
    g->fileTime = FileWriteTime(g->path);
    // A pad keeps the buttons it was given, also the next time it is seated: they go on record with its seat (which
    // is what counts for pads of a model with several pads) and under its GUID.
    g->seats.Remember(g->cur, g->input.Devices(), true);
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

void StartReleaseCheck(bool asked);
void ShowReleasePage();

void Activate(int id)
{
    if (!Enabled(id)) return;
    static const struct { int id; const wchar_t* name; } kNames[] = {
        { E_UPDATE, L"更新所有手柄" }, { E_UP, L"上移" }, { E_DOWN, L"下移" }, { E_APPLY, L"应用" },
        { E_AUTOUPDATE, L"开关:插入手柄时自动更新" }, { E_KBD, L"开关:1号控制器留空" }, { E_AUTOAPPLY, L"开关:自动应用" },
        { E_VIB_OFF, L"震动:不震动" }, { E_VIB_GAME, L"震动:原版" }, { E_VIB_STRONG, L"震动:加强" }, { E_VERSION, L"版本" },
        { E_KEYS, L"按键" }, { E_SETTINGS, L"游戏设置" },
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
    case E_AUTOUPDATE:
    case E_KBD:
    case E_AUTOAPPLY:
        if (id == E_AUTOUPDATE) g->cfg.autoAdd = !g->cfg.autoAdd;
        if (id == E_KBD) g->cfg.keyboardFirst = !g->cfg.keyboardFirst;
        if (id == E_AUTOAPPLY) g->cfg.live = !g->cfg.live;
        g->cfg.Save();
        Repaint();
        break;
    case E_VIB_OFF:
    case E_VIB_GAME:
    case E_VIB_STRONG:
        g->cfg.vibration = (Config::Vibration)(id - E_VIB_OFF);
        g->cfg.Save();
        ApplyVibration();
        UpdateGame();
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

void PaintMain(HDC dc)
{
    Canvas c(dc, g->dpi, ThemeFor(g->dark), g->fontFamily);
    const Theme& t = c.t;
    c.Fill(0, 0, kClientW, kClientH, 0, t.win);

    // the eight controllers
    c.Fill(kListCard.x, kListCard.y, kListCard.w, kListCard.h, 10, t.card);
    c.Stroke(kListCard.x, kListCard.y, kListCard.w, kListCard.h, 10, t.line);
    for (int n = 1; n <= 8; n++) {
        const Rc r = RowRect(n);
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
            c.Fill(28, r.y + 3, 22, 22, 6, t.live);
            c.Text(number, 28, r.y + 3, 22, 22, t.onLive, Canvas::Center, true, 8.5f);
        } else if (on) {
            // The badge colour is close to that of a selected row, where the badge takes the card colour instead.
            c.Fill(28, r.y + 3, 22, 22, 6, selected ? t.card : t.badge);
            c.Text(number, 28, r.y + 3, 22, 22, t.badgeText, Canvas::Center, true, 8.5f);
        } else {
            if (selected) c.Fill(28, r.y + 3, 22, 22, 6, t.card);
            c.Stroke(28, r.y + 3, 22, 22, 6, t.line);
            c.Text(number, 28, r.y + 3, 22, 22, t.mute, Canvas::Center, false, 8.5f);
        }

        if (empty) {
            if (n == 1 && g->cfg.keyboardFirst) c.Text(L"留空 · 键盘玩家", 62, r.y, 320, r.h, t.mute);
            else c.Text(g->bench.empty() ? L"空" : L"空 · 按键入座", 410, r.y, 130, r.h, t.mute);
            continue;
        }
        c.Text(ShortName(label.name), 62, r.y, 320, r.h, live ? t.liveText : away ? t.sub : t.text);
        if (live) {
            c.Dot(398, r.y + 14, 4, t.live);
            c.Text(L"有输入", 410, r.y, 130, r.h, t.liveText);
        } else if (on) {
            c.Dot(398, r.y + 14, 4, t.sub);
            c.Text(label.ignored ? L"已连接（虚拟）" : L"已连接", 410, r.y, 130, r.h, t.sub);
        } else {
            c.Dot(398, r.y + 14, 3.6f, t.mute, true);
            c.Text(L"已断开，位置保留", 410, r.y, 130, r.h, t.mute);
        }
    }

    // actions
    DrawButton(c, kUpdate, L"更新所有手柄", true, true, g->hover == E_UPDATE, g->pressed == E_UPDATE);
    const struct { const Rc& r; int id; bool up; } arrows[] = { { kUp, E_UP, true }, { kDown, E_DOWN, false } };
    for (const auto& a : arrows) {
        const bool enabled = Enabled(a.id);
        DrawButton(c, a.r, L"", false, enabled, g->hover == a.id, g->pressed == a.id);
        c.Chevron(a.r.x + a.r.w / 2, a.r.y + a.r.h / 2, a.up, enabled ? t.glyph : t.mute);
    }
    DrawButton(c, kKeys, L"按键…", false, Enabled(E_KEYS), g->hover == E_KEYS, g->pressed == E_KEYS);

    // vibration: one choice of three
    c.Text(L"震动", kVibLabel.x, kVibLabel.y, kVibLabel.w, kVibLabel.h, t.sub, Canvas::Right);
    c.Fill(kVib.x, kVib.y, kVib.w, kVib.h, 8, t.btn);
    c.Stroke(kVib.x, kVib.y, kVib.w, kVib.h, 8, t.line);
    static const wchar_t* const kVibNames[3] = { L"不震动", L"原版", L"加强" };
    for (int i = 0; i < 3; i++) {
        const Rc r = VibRect(i);
        const int id = E_VIB_OFF + i;
        const bool chosen = (int)g->cfg.vibration == i;
        if (chosen) c.Fill(r.x, r.y, r.w, r.h, 6, g->pressed == id ? t.primaryDown : t.primary);
        else if (g->hover == id) c.Fill(r.x, r.y, r.w, r.h, 6, g->pressed == id ? t.btnDown : t.btnHover);
        c.Text(kVibNames[i], r.x, r.y, r.w, r.h, chosen ? t.onPrimary : t.text, Canvas::Center, chosen);
    }

    // options
    DrawSwitch(c, kAutoUpdate, L"插入手柄时自动更新", g->cfg.autoAdd);
    DrawSwitch(c, kKbd, L"1 号留空（键盘玩家）", g->cfg.keyboardFirst);
    DrawButton(c, kSettings, L"游戏设置…", false, true, g->hover == E_SETTINGS, g->pressed == E_SETTINGS);

    // the game
    c.Fill(kGameCard.x, kGameCard.y, kGameCard.w, kGameCard.h, 10, t.card);
    c.Stroke(kGameCard.x, kGameCard.y, kGameCard.w, kGameCard.h, 10, t.line);
    c.Dot(32, kGameCard.y + 25, 5, g->gameDot == DotOk ? t.live : g->gameDot == DotWarn ? t.warn : t.mute);
    const float titleWidth = c.TextWidth(g->gameTitle, true);
    c.Text(g->gameTitle, 46, kGameCard.y, titleWidth + 12, kGameCard.h, t.text, Canvas::Left, true);
    const float detailX = 46 + titleWidth + 14;
    c.Text(g->gameDetail, detailX, kGameCard.y, kApply.x - 8 - detailX, kGameCard.h, t.sub);
    DrawButton(c, kApply, L"应用", false, g->canApply, g->hover == E_APPLY, g->pressed == E_APPLY);
    c.Toggle(kAutoApply.x + 4, kAutoApply.y + 7, g->cfg.live);
    c.Text(L"自动应用", kAutoApply.x + 48, kAutoApply.y, kAutoApply.w - 48, kAutoApply.h, t.text);

    c.Text(g->status, kStatus.x, kStatus.y, kStatus.w, kStatus.h, t.sub, Canvas::Left, false, 9, true);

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
        { kUpdate, E_UPDATE }, { kUp, E_UP }, { kDown, E_DOWN }, { kAutoUpdate, E_AUTOUPDATE }, { kKbd, E_KBD },
        { kApply, E_APPLY }, { kAutoApply, E_AUTOAPPLY }, { kKeys, E_KEYS }, { kSettings, E_SETTINGS },
    };
    for (const auto& p : parts)
        if (p.r.Has(x, y)) return p.id;
    for (int i = 0; i < 3; i++)
        if (VibRect(i).Has(x, y)) return E_VIB_OFF + i;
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
// player is gone. A round starts when "update all pads" finds more pads than controllers, and when a player
// holds LT and "select" for a few seconds - on any connected pad, also one without a controller. That pad keeps
// going on the first controller; every other connected pad waits until it is used.
// For a running game, emptying the controllers is the full re-apply: side selections are reset, a match is
// interrupted. The pads that come back afterwards take free controllers, which disturbs nobody.

const int kSlotLT = 4, kSlotLB = 6, kSlotRB = 7, kSlotSelect = 9;       // button slots of settings.dat
// What a player asks for by holding LT and "select": told by what else is held.
enum {
    HoldReset,          // nothing else: the game takes all pads in again; a round of "press to take a seat" when they do not all fit
    HoldGrab,           // LB: this pad takes controller 1
    HoldEmptyFirst,     // RB: the same as HoldReset, but controller 1 is to be empty
    HoldNothing,        // LB and RB: not a wish
};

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

void BuzzTick()
{
    for (size_t i = g->buzzing.size(); i-- > 0;) {
        App::Buzz& b = g->buzzing[i];
        b.steps--;
        const bool on = b.steps > 0 && b.steps % 2 == 1;
        XusbVibrate(b.pad, on ? 150 : 0, on ? 150 : 0);
        if (b.steps > 0) continue;
        CloseHandle(b.pad);
        g->buzzing.erase(g->buzzing.begin() + i);
    }
    if (g->buzzing.empty()) KillTimer(g->hwnd, T_BUZZ);
}

// Short pulses on one pad. Only pads with an Xbox-type driver can be shaken; none is when vibration is switched off.
void BuzzPad(const std::wstring& path, int pulses)
{
    if (g->cfg.vibration == Config::VibrationOff || path.empty() || pulses < 1) return;
    const HANDLE pad = XusbOpen(XusbInterfaceOf(path));
    if (pad == INVALID_HANDLE_VALUE) return;
    XusbVibrate(pad, 150, 150);
    g->buzzing.push_back({ pad, 2 * pulses - 1 });
    SetTimer(g->hwnd, T_BUZZ, 160, nullptr);
}

void StopBuzz()
{
    for (const App::Buzz& b : g->buzzing) {
        XusbVibrate(b.pad, 0, 0);
        CloseHandle(b.pad);
    }
    g->buzzing.clear();
}

// ---- a round

// first: the pad whose player asked for the round; it takes the first controller. Null when it was asked for
// in the window: then all controllers are empty until somebody presses something.
// from: the first controller of the round, 0 = what the option says. keys: what was held on the pad, for the message.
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
        what = Fmt(L"「%s」长按了 %s：座位已清空，%s它坐控制器 %d。其他手柄按任意键入座，先按的坐前面。", PadName(*first).c_str(), keys,
            from != From() ? L"1 号留空，" : L"", from);
    else what = Fmt(L"连着 %d 个手柄，位置只有 %d 个：座位已清空，按任意键入座，先按的坐前面。", connected, 8 - from + 1);
    Log(L"按键入座: 开始一轮（%s），从控制器 %d 排起，%d 只手柄等着按键", first ? L"手柄上长按" : L"窗口里要求", from, (int)bench.size());
    g->bench.swap(bench);
    g->roundFrom = from != From() ? from : 0;
    BenchChanged();
    Commit(next, what, false, false);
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
                g->cfg.holdRefresh ? Fmt(L"长按 LT + 选择 %d 秒，大家重新入座。", g->cfg.holdSeconds).c_str() : L"点「更新所有手柄」，大家重新入座。");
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

// A player held LT and "select" on this pad. With a controller for every connected pad nobody has to do anything:
// everybody keeps the seat, a pad without one is given a free one, and a running game takes all its pads in
// again - which is what frees a side that somebody chose and then left. Only the first controller is put right
// on the way (AssignRequest::Settle): somebody has to sit on it, unless it is left to the keyboard.
// With more pads than controllers it takes a round of "press to take a seat".
// emptyFirst: RB was held as well - controller 1 is to be empty this time, whatever the option says (the option
// itself stays as it is).
void HoldAsked(const PadDevice& asked, bool emptyFirst)
{
    const int from = emptyFirst ? 2 : From();
    const wchar_t* keys = emptyFirst ? L"LT + RB + 选择" : L"LT + 选择";
    const std::vector<PadDevice>& pads = g->input.Devices();
    int connected = 0;
    for (const PadDevice& d : pads)
        if (!d.ignored && !d.path.empty()) connected++;
    if (connected > 8 - from + 1) {
        StartSeatRound(&asked, from, keys);
        return;
    }
    AssignRequest rq;
    rq.op = AssignRequest::Settle;
    rq.from = from;
    rq.seats = &g->seats;
    rq.order.push_back(asked.instance);
    for (const App::Waiting& w : g->bench) {        // whoever waited sits down now, with the buttons it has
        AssignRequest::Carried c;
        c.path = w.path;
        memcpy(c.rules, w.rules, sizeof c.rules);
        rq.carried.push_back(c);
    }
    SettingsData next;
    const AssignResult r = BuildAssignment(g->cur, pads, g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        return;
    }
    std::wstring what = Fmt(L"「%s」长按了 %s：", PadName(asked).c_str(), keys);
    if (!r.moved) {
        what += emptyFirst ? L"1 号本来就空着，座位不变。" : L"座位不变。";
    } else if (GuidEq(r.movedPad, asked.instance)) {
        what += Fmt(L"它换到控制器 %d，其他座位不变。", r.moved);
    } else {
        // Controller 1 is to be empty, and another pad sat there.
        const PadDevice* other = g->input.Find(r.movedPad);
        what += Fmt(L"1 号留空，原来在 1 号的「%s」换到控制器 %d，其他座位不变。", other ? PadName(*other).c_str() : L"手柄", r.moved);
    }
    Log(L"按键入座: 连着 %d 只手柄，都坐得下：%s，让游戏重新接入所有手柄", connected, r.moved ? L"把 1 号位摆正" : L"座位不变");
    if (!g->bench.empty()) {
        g->bench.clear();
        BenchChanged();
    }
    Commit(next, what, true, false, true);
    for (const PadDevice& d : g->input.Devices())
        if (!d.ignored) BuzzPad(d.path, 2);
}

// A player held LT, LB and "select" on this pad: it takes controller 1, whoever sits there, and whether or not
// that controller is left to the keyboard (the option itself stays as it is). The pad that sat there gets the
// controller this one came from, or a free one; when there is none, it waits like the pads of a round of "press
// to take a seat". A running game takes all its pads in again.
void GrabAsked(const PadDevice& asked)
{
    const std::vector<PadDevice>& pads = g->input.Devices();
    int connected = 0;
    for (const PadDevice& d : pads)
        if (!d.ignored && !d.path.empty()) connected++;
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
        AssignRequest::Carried c;
        c.path = w.path;
        memcpy(c.rules, w.rules, sizeof c.rules);
        rq.carried.push_back(c);
    }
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
    std::wstring what = Fmt(L"「%s」长按了 LT + LB + 选择：", PadName(asked).c_str());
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
    Log(L"按键入座: %s 抢占控制器 1（连着 %d 只手柄，%d 只等着按键）", PadName(asked).c_str(), connected, (int)bench.size());
    g->bench.swap(bench);
    BenchChanged();
    Commit(next, what, true, false, true);
    for (const PadDevice& d : g->input.Devices())
        if (!d.ignored) BuzzPad(d.path, 2);
}

// Looks whether LT and "select" are held on a pad - alone, with LB or with RB, which are three different wishes -
// and acts on it when they were for long enough.
void HoldTick()
{
    if (!g->cfg.holdRefresh || g->optionsOpen) {
        g->holds.clear();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    std::vector<App::Hold> holds;       // made anew every time: a pad that let go, or left, drops out
    const PadDevice* asked = nullptr;
    int kind = HoldReset;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored || d.path.empty() || !d.active) continue;
        PadState state;
        if (!g->input.Last(d.instance, state)) continue;
        // Which controls LT and "select" are depends on the pad's buttons.
        HidRule rules[24];
        if (const App::Waiting* w = Benched(d)) memcpy(rules, w->rules, sizeof rules);
        else RulesFor(d, g->cur, g->roster, &g->seats, rules);
        if (!RuleHeld(rules[kSlotLT], state, d.hasAxis) || !RuleHeld(rules[kSlotSelect], state, d.hasAxis)) continue;
        const bool lb = RuleHeld(rules[kSlotLB], state, d.hasAxis), rb = RuleHeld(rules[kSlotRB], state, d.hasAxis);
        App::Hold h;
        h.path = d.path;
        h.kind = lb && rb ? HoldNothing : lb ? HoldGrab : rb ? HoldEmptyFirst : HoldReset;
        h.since = now;
        for (const App::Hold& was : g->holds) {
            if (!SamePadPath(was.path, d.path)) continue;
            h.fired = was.fired;
            // LB or RB went down or up meanwhile: that is another wish, and its time starts anew.
            if (was.kind == h.kind) h.since = was.since;
        }
        if (!asked && !h.fired && h.kind != HoldNothing && now - h.since >= (ULONGLONG)g->cfg.holdSeconds * 1000) {
            asked = &d;
            kind = h.kind;
        }
        holds.push_back(h);
    }
    // One wish at a time, however many pads asked at the same moment: they all have to let go before they can ask again.
    if (asked)
        for (App::Hold& h : holds) h.fired = true;
    g->holds.swap(holds);
    if (asked) {
        Log(L"按键入座: %s 上 %s按住了 %d 秒", PadName(*asked).c_str(),
            kind == HoldGrab ? L"LT、LB 和选择" : kind == HoldEmptyFirst ? L"LT、RB 和选择" : L"LT 和选择", g->cfg.holdSeconds);
        if (kind == HoldGrab) GrabAsked(*asked);
        else HoldAsked(*asked, kind == HoldEmptyFirst);
    }
}

// ---------------------------------------------------------------- main window

void SizeToClient(HWND hwnd, const CREATESTRUCTW* cs)
{
    RECT rc = { 0, 0, MulDiv((int)kClientW, g->dpi, 96), MulDiv((int)kClientH, g->dpi, 96) };
    AdjustWindowRectExForDpi(&rc, cs->style, FALSE, cs->dwExStyle, g->dpi);
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void OnKey(WPARAM key)
{
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    switch (key) {
    case VK_UP:
    case VK_DOWN: {
        const int delta = key == VK_UP ? -1 : 1;
        if (ctrl) {
            Activate(key == VK_UP ? E_UP : E_DOWN);
        } else {
            g->selected = g->selected ? std::min(std::max(g->selected + delta, 1), 8) : (key == VK_UP ? 8 : 1);
            Repaint();
        }
        break;
    }
    case VK_ESCAPE:
        g->selected = 0;
        Repaint();
        break;
    case VK_F5:
        Activate(E_UPDATE);
        break;
    }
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
        RefreshList(true);
        UpdateGame();
        for (const PadDevice& d : g->input.Devices()) g->deviceSignature += GuidStr(d.instance) + L"|" + d.path + L"\n";
        LogSnapshot(L"启动");
        FollowSeats();
        g->seats.Remember(g->cur, g->input.Devices(), true);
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
    case WM_KEYDOWN:
        OnKey(wp);
        return 0;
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
        else if (LOWORD(wp) == IDM_TRAY_EXIT) DestroyWindow(hwnd);
        return 0;
    case WM_TIMER:
        if (wp == T_POLL) {
            g->input.Poll();
            RefreshList(false);
            // Not on a list of pads that is about to be read again.
            if (!g->enumPending) {
                HoldTick();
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
