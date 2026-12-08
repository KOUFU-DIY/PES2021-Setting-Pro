// The window: eight controllers, "update all pads", and applying the result to a running game.
// Everything in it is drawn by the program itself (see draw.h); there are no child controls.
// Every change is written to settings.dat immediately.
#include "app.h"
#include "diag.h"
#include "draw.h"
#include "log.h"
#include "mapping.h"
#include "release.h"
#include "rumble.h"
#include <dbt.h>
#include <shellapi.h>
#include <windowsx.h>

namespace {

const wchar_t kMainClass[] = L"PES2021SettingsPro.Main";
const wchar_t kJoinClass[] = L"PES2021SettingsPro.Join";
const wchar_t kTitle[] = L"PES2021 Settings Pro " APP_VERSION;
// Device interface class of HID devices, to be told which device arrived or left.
const GUID kHidInterface = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };
const UINT WM_APP_JOIN = WM_APP + 1;    // open the "press a button" window
const UINT WM_APP_TRAY = WM_APP + 2;    // notification icon callback
const UINT WM_APP_SHOW = WM_APP + 3;    // a second start asks the running window to show itself
const UINT WM_APP_RELEASE = WM_APP + 4; // the look for a newer release has an answer (lParam: ReleaseCheck*, to be deleted)

enum : UINT_PTR { T_POLL = 1, T_GAME, T_REENUM, T_JOIN, T_RELEASE };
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
const Rc kUpdate = { 12, 272, 150, 34 }, kUp = { 170, 272, 34, 34 }, kDown = { 210, 272, 34, 34 };
// "vibration": a label and one choice of three, at the right end of the same row
const Rc kVibLabel = { 284, 272, 56, 34 }, kVib = { 348, 274, 200, 30 };
Rc VibRect(int i) { return { kVib.x + 2 + i * 66, kVib.y + 2, 64, kVib.h - 4 }; }
const Rc kAutoUpdate = { 12, 316, 236, 28 }, kKbd = { 262, 316, 286, 28 };      // switch and its label
const Rc kGameCard = { 12, 356, 536, 50 }, kApply = { 330, 364, 72, 34 }, kAutoApply = { 414, 364, 128, 34 };
const Rc kStatus = { 14, 412, 532, 38 };
const Rc kFooter = { 14, 450, 532, 18 };        // the program's version at its right end, a link
Rc RowRect(int n) { return { 18, 14.0f + (n - 1) * 30, 524, 28 }; }

const float kJoinW = 440, kJoinH = 358;
const Rc kJoinHint = { 14, 10, 412, 44 }, kJoinCard = { 12, 60, 416, 238 };
const Rc kJoinOk = { 12, 312, 110, 34 }, kJoinReset = { 132, 312, 90, 34 }, kJoinCancel = { 338, 312, 90, 34 };

// Things that can be pointed at. 1..8 are the controller rows.
enum {
    E_NONE = 0, E_UPDATE = 20, E_UP, E_DOWN, E_AUTOUPDATE, E_KBD, E_APPLY, E_AUTOAPPLY, E_VERSION,
    E_VIB_OFF = 30, E_VIB_GAME, E_VIB_STRONG,       // in the order of Config::Vibration
    J_OK = 40, J_RESET, J_CANCEL,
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

    HWND join = nullptr;
    bool joinDone = false, joinAccepted = false;
    int joinHover = 0, joinPressed = 0;
    bool joinTracking = false;
    std::vector<GUID> joinOrder;
    std::vector<std::pair<GUID, unsigned>> joinBase;    // press counter of each pad when it was first looked at
};
App* g = nullptr;

int From() { return g->cfg.keyboardFirst ? 2 : 1; }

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

// Connected pads that could sit somewhere but do not.
int UnseatedCount()
{
    int count = 0;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored) continue;
        bool seated = false;
        for (int n = 1; n <= 8; n++) seated = seated || GuidEq(g->cur.hid[n].guid, d.instance);
        if (!seated) count++;
    }
    return count;
}

bool Enabled(int id)
{
    const int n = g->selected;
    const bool movable = n >= 1 && !GuidIsNull(g->cur.hid[n].guid);
    switch (id) {
    case E_UP: return movable && n >= 2;
    case E_DOWN: return movable && n <= 7;
    case E_APPLY: return g->canApply;
    case J_OK: return !g->joinOrder.empty();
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
                canApply = !(g->cur.flags & F_XINPUT);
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
void Commit(const SettingsData& next, const std::wstring& what, bool keepVacant, bool automatic)
{
    CommitResult c = CommitSettings(g->path, g->cur, next, !g->backupDone, g->cfg.live && !g->customPath,
        automatic ? LiveGame::LightOnly : LiveGame::Auto, g->live, g->roster, g->input.Devices(), g->cfg);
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

void StartJoin();

void DoAssign(AssignRequest::Op op, const std::vector<GUID>* order = nullptr)
{
    AssignRequest rq;
    rq.op = op;
    rq.from = From();
    rq.seats = &g->seats;
    if (order) rq.order = *order;
    SettingsData next;
    AssignResult r = BuildAssignment(g->cur, g->input.Devices(), g->roster, g->cfg, rq, next);
    if (!r.ok) {
        SetStatus(r.message);
        if (op == AssignRequest::Update && r.leftOut) StartJoin();     // more pads than controllers
        return;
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
    if (g->seats.Reconcile(next, g->input.Devices())) Commit(next, L"同型号手柄的编号变了，已按原来的座位调整。", true, true);
}

// Brings the running game in line when it does not hold what it should - as far as that is possible without
// disturbing the pads in use; anything more waits for the user to press "apply".
// retry: try again even if the same situation was already tried (something changed that may have fixed it).
void SyncGame(const wchar_t* why, bool retry)
{
    if (!g->cfg.live || g->customPath || (g->cur.flags & F_XINPUT)) return;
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
    if (g->join) {
        InvalidateRect(g->join, nullptr, FALSE);
        return;
    }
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

void StartReleaseCheck(bool asked);
void ShowReleasePage();

void Activate(int id)
{
    if (!Enabled(id)) return;
    static const struct { int id; const wchar_t* name; } kNames[] = {
        { E_UPDATE, L"更新所有手柄" }, { E_UP, L"上移" }, { E_DOWN, L"下移" }, { E_APPLY, L"应用" },
        { E_AUTOUPDATE, L"开关:插入手柄时自动更新" }, { E_KBD, L"开关:1号控制器留空" }, { E_AUTOAPPLY, L"开关:自动应用" },
        { E_VIB_OFF, L"震动:不震动" }, { E_VIB_GAME, L"震动:原版" }, { E_VIB_STRONG, L"震动:加强" }, { E_VERSION, L"版本" },
    };
    for (const auto& n : kNames)
        if (n.id == id) Log(L"点击: %s（选中的位置=%d）", n.name, g->selected);

    switch (id) {
    case E_UPDATE: DoAssign(AssignRequest::Update); break;
    case E_UP: MoveSlot(g->selected, -1); break;
    case E_DOWN: MoveSlot(g->selected, +1); break;
    case E_APPLY: ApplyNow(); break;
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
            else c.Text(L"空", 410, r.y, 130, r.h, t.mute);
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
    DrawSwitch(c, kKbd, L"1 号控制器留空（键盘玩家占位）", g->cfg.keyboardFirst);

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

void PaintJoin(HDC dc)
{
    Canvas c(dc, g->dpi, ThemeFor(g->dark), g->fontFamily);
    const Theme& t = c.t;
    const int capacity = 8 - From() + 1;
    c.Fill(0, 0, kJoinW, kJoinH, 0, t.win);
    c.Text(Fmt(L"请每位玩家按一下自己手柄上的任意键（或推一下摇杆），按先后顺序入座。从控制器 %d 排起，最多 %d 个；没按的手柄不入座。",
        From(), capacity), kJoinHint.x, kJoinHint.y, kJoinHint.w, kJoinHint.h, t.sub, Canvas::Left, false, 9, true);

    c.Fill(kJoinCard.x, kJoinCard.y, kJoinCard.w, kJoinCard.h, 10, t.card);
    c.Stroke(kJoinCard.x, kJoinCard.y, kJoinCard.w, kJoinCard.h, 10, t.line);
    if (g->joinOrder.empty()) {
        c.Text(L"等待按键…", kJoinCard.x, kJoinCard.y, kJoinCard.w, kJoinCard.h, t.mute, Canvas::Center);
    }
    for (size_t i = 0; i < g->joinOrder.size(); i++) {
        const float y = kJoinCard.y + 8 + (float)i * 28;
        PadLabel label = DescribePad(g->joinOrder[i], g->input.Devices(), g->roster, g->cfg);
        c.Fill(28, y + 3, 22, 22, 6, t.live);
        c.Text(Fmt(L"%d", From() + (int)i), 28, y + 3, 22, 22, t.onLive, Canvas::Center, true, 8.5f);
        c.Text(ShortName(label.name), 62, y, 340, 28, t.text);
    }

    DrawButton(c, kJoinOk, L"完成", true, Enabled(J_OK), g->joinHover == J_OK, g->joinPressed == J_OK);
    DrawButton(c, kJoinReset, L"重来", false, true, g->joinHover == J_RESET, g->joinPressed == J_RESET);
    DrawButton(c, kJoinCancel, L"取消", false, true, g->joinHover == J_CANCEL, g->joinPressed == J_CANCEL);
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
    if (g->join) {
        ApplyTitleBar(g->join, ThemeFor(g->dark));
        InvalidateRect(g->join, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------- pointing

int HitMain(float x, float y)
{
    for (int n = 1; n <= 8; n++)
        if (RowRect(n).Has(x, y)) return n;
    const struct { const Rc& r; int id; } parts[] = {
        { kUpdate, E_UPDATE }, { kUp, E_UP }, { kDown, E_DOWN }, { kAutoUpdate, E_AUTOUPDATE }, { kKbd, E_KBD },
        { kApply, E_APPLY }, { kAutoApply, E_AUTOAPPLY },
    };
    for (const auto& p : parts)
        if (p.r.Has(x, y)) return p.id;
    for (int i = 0; i < 3; i++)
        if (VibRect(i).Has(x, y)) return E_VIB_OFF + i;
    if (g->versionLink.Has(x, y)) return E_VERSION;
    return E_NONE;
}

int HitJoin(float x, float y)
{
    if (kJoinOk.Has(x, y)) return J_OK;
    if (kJoinReset.Has(x, y)) return J_RESET;
    if (kJoinCancel.Has(x, y)) return J_CANCEL;
    return E_NONE;
}

// Mouse handling shared by both windows: hover, press, and "clicked" when released over what was pressed.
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

// ---------------------------------------------------------------- "press a button to take a seat"

void JoinReset()
{
    g->joinOrder.clear();
    g->joinBase.clear();
    for (const PadDevice& d : g->input.Devices()) g->joinBase.emplace_back(d.instance, d.presses);
    if (g->join) InvalidateRect(g->join, nullptr, FALSE);
}

void JoinTick()
{
    const int capacity = 8 - From() + 1;
    bool changed = false;
    for (const PadDevice& d : g->input.Devices()) {
        if (d.ignored) continue;
        unsigned* base = nullptr;
        for (auto& e : g->joinBase)
            if (GuidEq(e.first, d.instance)) base = &e.second;
        if (!base) {        // plugged in while the window is open
            g->joinBase.emplace_back(d.instance, d.presses);
            continue;
        }
        if (d.presses == *base || (int)g->joinOrder.size() >= capacity) continue;
        bool listed = false;
        for (const GUID& x : g->joinOrder) listed = listed || GuidEq(x, d.instance);
        if (listed) continue;
        g->joinOrder.push_back(d.instance);
        changed = true;
    }
    if (changed) InvalidateRect(g->join, nullptr, FALSE);
}

void JoinActivate(int id)
{
    if (!Enabled(id)) return;
    if (id == J_OK) {
        g->joinAccepted = true;
        g->joinDone = true;
    } else if (id == J_RESET) {
        JoinReset();
    } else if (id == J_CANCEL) {
        g->joinDone = true;
    }
}

LRESULT CALLBACK JoinProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g->join = hwnd;
        g->joinHover = g->joinPressed = E_NONE;
        g->joinTracking = false;
        ApplyTitleBar(hwnd, ThemeFor(g->dark));
        JoinReset();
        SetTimer(hwnd, T_JOIN, 40, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintWindow(hwnd, PaintJoin);
        return 0;
    case WM_TIMER:
        if (wp == T_JOIN) JoinTick();
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        if (int id = Pointer(hwnd, msg, lp, HitJoin, g->joinHover, g->joinPressed, g->joinTracking)) JoinActivate(id);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_RETURN) JoinActivate(J_OK);
        else if (wp == VK_ESCAPE) JoinActivate(J_CANCEL);
        return 0;
    case WM_CLOSE:
        g->joinDone = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void StartJoin()
{
    if (g->join) return;
    if (g->inTray) ShowFromTray();
    g->joinDone = g->joinAccepted = false;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT rc = { 0, 0, MulDiv((int)kJoinW, g->dpi, 96), MulDiv((int)kJoinH, g->dpi, 96) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, WS_EX_DLGMODALFRAME, g->dpi);
    RECT owner;
    GetWindowRect(g->hwnd, &owner);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    HWND join = CreateWindowExW(WS_EX_DLGMODALFRAME, kJoinClass, L"按键入座", style,
        owner.left + (owner.right - owner.left - w) / 2, owner.top + (owner.bottom - owner.top - h) / 2, w, h,
        g->hwnd, nullptr, g->inst, nullptr);
    if (!join) return;
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(join, SW_SHOW);
    SetFocus(join);

    MSG msg;
    while (!g->joinDone) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(g->hwnd, TRUE);
    DestroyWindow(join);
    g->join = nullptr;
    SetForegroundWindow(g->hwnd);

    std::wstring joined;
    for (const GUID& x : g->joinOrder) joined += L" " + GuidStr(x).substr(0, 8);
    Log(L"按键入座: %s，顺序:%s", g->joinAccepted ? L"确认" : L"取消", joined.empty() ? L" (无)" : joined.c_str());
    if (g->joinAccepted) {
        std::vector<GUID> order = g->joinOrder;
        DoAssign(AssignRequest::Ordered, &order);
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
        if (wp == SIZE_MINIMIZED && !g->join) {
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
        } else if (wp == T_GAME) {
            // Not while the list of pads is out of date: a pad that just left would look like one the game lost.
            if (!g->enumPending) {
                UpdateGame();
                SyncGame(L"定时检查", false);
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
        StartJoin();
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        Log(L"窗口关闭");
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
    LogOpen(opt.startJoin ? L"窗口，直接进入按键入座" : L"窗口");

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
    wc.lpfnWndProc = JoinProc;
    wc.lpszClassName = kJoinClass;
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
