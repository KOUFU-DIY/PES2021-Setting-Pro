// The "player data" window. Drawn by the program itself like the others (draw.h): the 32 sets in a list, and
// beside it the set that is picked there. The one thing in it that is not drawn is the field a name is typed
// into, which is a control of Windows - with that it takes every keyboard and input method there is.
#include "playerwin.h"
#include "draw.h"
#include "log.h"
#include "sysdata.h"
#include <commdlg.h>
#include <windowsx.h>

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.Players";
enum : UINT_PTR { T_REFRESH = 1 };

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi
const float kW = 912, kH = 572;
const float kRow = 44;                                          // a row of a form
const Rc kList = { 12, 12, 300, 480 };                          // the 32 sets, all in view: 1..16 and 17..32
Rc SetRow(int i) { return { 18.0f + (i / 16) * 146, 28.0f + (i % 16) * 28, 142, 26 }; }
const float kHeadX = 324;                                       // where the set that is shown begins
// Beside the name: giving it another one. While that is done, "yes" and "no" stand there.
const Rc kRename = { 836, 16, 64, 30 }, kNameYes = { 724, 16, 84, 30 }, kNameNo = { 816, 16, 84, 30 };
const Rc kNameField = { kHeadX, 16, 388, 30 };                  // where the name is typed while it is being changed
// Under the name: what is done with a whole set. While one of these asks whether it is meant, the question stands
// in this row, with "yes" and "no" at its end.
const float kActY = 54;
const Rc kCopy = { 468, kActY, 84, 30 }, kSwap = { 560, kActY, 96, 30 }, kReset = { 664, kActY, 84, 30 };
const Rc kExport = { 756, kActY, 68, 30 }, kImport = { 832, kActY, 68, 30 };
const Rc kYes = { 724, kActY, 84, 30 }, kNo = { 816, kActY, 84, 30 };
const Rc kCardA = { 324, 96, 284, 7 * kRow };                   // how this player plays
const Rc kCardB = { 616, 96, 284, 7 * kRow };                   // what this player sees
const Rc kPlans = { 324, 412, 576, 80 };
const float kNoteY = 500;                                       // the line about what just happened
const Rc kClose = { kW - 12 - 84, kH - 44, 84, 32 };
// Beside "close": what is done with all 32 sets at once.
const Rc kImportAll = { kClose.x - 8 - 96, kClose.y, 96, 32 }, kExportAll = { kImportAll.x - 8 - 96, kClose.y, 96, 32 };

// Things that can be pointed at.
enum {
    P_NONE = 0, P_CLOSE, P_RENAME, P_COPY, P_SWAP, P_RESET, P_EXPORT, P_IMPORT, P_EXPORTALL, P_IMPORTALL, P_OK, P_CANCEL, P_CURSORNAME,
    P_SWITCH = 20,          // + 0..4, in the order of kSwitches
    P_SET = 100,            // + 0..31
    P_CHOICE = 200,         // + 10 * the row (in the order of kChoices) + the option
};
static_assert(P_CURSORNAME < P_SWITCH, "the things that stand alone have to stay below the first group");

// What is settled with one choice of several. The first seven are the rows of the left card.
struct Choice {
    const wchar_t* name;
    size_t at;              // in the set
    int count;
    const wchar_t* options[4];      // by the value that stands in the set
    float each;             // how wide an option is drawn
};
const Choice kChoices[] = {
    { L"移动操作输入", sysdata::kPdMove, 2, { L"左摇杆", L"方向键" }, 56 },
    { L"指令配置", sysdata::kPdCommands, 3, { L"标准", L"替补", L"自定义" }, 46 },
    { L"传球支援度", sysdata::kPdPass, 4, { L"关", L"1 级", L"2 级", L"3 级" }, 36 },
    { L"空位传球", sysdata::kPdThrough, 2, { L"基本", L"进阶" }, 50 },
    { L"射门类型", sysdata::kPdShot, 3, { L"基本", L"进阶", L"手动" }, 46 },
    { L"队友控制", sysdata::kPdTeammate, 2, { L"助攻", L"手动" }, 50 },
    { L"自动滑铲", sysdata::kPdSlide, 3, { L"辅助", L"半自动", L"关" }, 46 },
    { L"光标变更", sysdata::kPdCursor, 4, { L"辅助", L"半辅助", L"无辅助", L"固定" }, 44 },
};
enum { ChoiceCommands = 1, ChoiceCursor = 7, ChoicesLeft = 7 };
// What is shown or done by itself: a byte each, 0 = yes.
const struct {
    const wchar_t* name;
    size_t at;
} kSwitches[5] = {
    { L"下一个球员指标", sysdata::kPdNextPlayer }, { L"方向指示", sysdata::kPdDirection }, { L"目标指示", sysdata::kPdTarget },
    { L"定位指示", sysdata::kPdPosition }, { L"自动假动作", sysdata::kPdFeint },
};
// What stands at the cursor, as the game's menu for personal data offers it and in its words. That menu leaves
// out 0, which the game's other menus have as the first choice ("玩家姓名", the name of the online account).
const struct {
    int value;
    const wchar_t* name;
} kCursorNames[] = { { 1, L"关" }, { 2, L"控制器数量" }, { 3, L"玩家名称" }, { 4, L"个人数据名称" } };

// What the two buttons "yes" and "no" are about, while they stand in place of the usual three.
enum Mode {
    ModeNone,
    ModeRename,     // a name is being typed
    ModeCopy,       // the settings of the set are about to go over those of another
    ModeSwap,       // the set is about to change places with another
    ModeReset,      // the settings of the set are about to be made what the game starts a set with
    ModeImport,     // the set is about to be made what a file holds
    ModeImportAll,  // all 32 sets are about to be made what a file holds
};

struct Win {
    PlayersHost host;
    HWND hwnd = nullptr;
    int dpi = 96;
    SystemStore store;
    int set = 0;                        // the set that is shown, 0..31
    int user[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // by controller: the set it plays with right now, -1 = none

    struct Hit {
        Rc r;
        int id;
    };
    std::vector<Hit> hits;              // what the last paint put where
    int hover = P_NONE, pressed = P_NONE;
    bool tracking = false;

    std::wstring note;                  // one line about what just happened, or what is being asked
    bool warn = false;                  // ... and it is a complaint or a question

    int mode = ModeNone;
    int target = -1;                    // ModeCopy, ModeSwap: the other set
    std::wstring question;              // what "yes" and "no" are asked about, in words
    std::vector<uint8_t> imported;      // ModeImport, ModeImportAll: the set, or the 32 sets, that were read from the file
    std::wstring importedFrom;          // ... and the name of that file
    HWND edit = nullptr;                // ModeRename: the field the name is typed into
    WNDPROC editProc = nullptr;         // ... what handled its messages before this program stepped in
    HFONT editFont = nullptr;
    HBRUSH editBrush = nullptr;         // ... and what it is painted with

    Rc cursorNameBox = {};              // where the name at the cursor is shown: its list opens below
};
Win w;      // there is one such window at most; w.hwnd says whether it is open

void Redraw()
{
    if (w.hwnd) InvalidateRect(w.hwnd, nullptr, FALSE);
}

void Say(const std::wstring& text, bool warn = false)
{
    w.note = text;
    w.warn = warn;
    Redraw();
}

bool InGame() { return w.store.Where() == SystemStore::Game; }

// ---------------------------------------------------------------- what the sets say

// "数据 3" for a set without a name: what the game's own menu calls it.
std::wstring NameOf(int set)
{
    const uint8_t* data = w.store.Personal(set);
    const std::wstring name = data ? FromUtf8((const char*)data, sysdata::kPdNameSize) : L"";
    return name.empty() ? Fmt(L"数据 %d", set + 1) : name;
}

bool Named(int set)
{
    const uint8_t* data = w.store.Personal(set);
    return data && data[0];
}

// The team a game plan of the set was saved for; empty when that plan was never saved.
std::wstring PlanTeam(int set, int plan)
{
    const uint8_t* data = w.store.Personal(set);
    return data ? FromUtf8((const char*)data + sysdata::kPdPlans + plan * sysdata::kPdPlanSize, 32) : L"";
}

// Somebody has given the set a name, set something in it or saved a game plan with it.
bool Touched(int set)
{
    const uint8_t* data = w.store.Personal(set);
    if (!data) return false;
    if (data[0] || memcmp(data + sysdata::kPdSettings, sysdata::kPdDefaults, sysdata::kPdSettingsSize) != 0) return true;
    for (int plan = 0; plan < sysdata::kPdPlanCount; plan++)
        if (data[sysdata::kPdPlans + plan * sysdata::kPdPlanSize]) return true;
    return false;
}

// The controller (1..8) that plays with the set in the game right now; 0 when none does.
int UserOf(int set)
{
    for (int c = 0; c < 8; c++)
        if (w.user[c] == set) return c + 1;
    return 0;
}

// Looks at the data again, and at who plays with what; the window is drawn anew when something changed.
void Refresh()
{
    bool changed = w.store.Refresh();
    int user[8];
    for (int& u : user) u = -1;
    if (w.host.inUse) w.host.inUse(user);
    if (memcmp(user, w.user, sizeof user) != 0) {
        memcpy(w.user, user, sizeof user);
        changed = true;
    }
    if (changed) Redraw();
}

// ---------------------------------------------------------------- what a click does

// Leaves what "yes" and "no" were about, without doing it.
void EndMode()
{
    if (w.edit) {
        const HWND edit = w.edit;
        w.edit = nullptr;       // first: with the field gone the keyboard comes back to the window, which would hand it on
        DestroyWindow(edit);
        if (w.hwnd) SetFocus(w.hwnd);
    }
    if (w.editFont) DeleteObject(w.editFont);
    if (w.editBrush) DeleteObject(w.editBrush);
    w.editFont = nullptr;
    w.editBrush = nullptr;
    w.editProc = nullptr;
    w.mode = ModeNone;
    w.target = -1;
    w.question.clear();
    w.imported.clear();
    w.importedFrom.clear();
    Redraw();
}

// Asks whether something is meant: "yes" and "no" appear with the question.
void Ask(int mode, int target, const std::wstring& question)
{
    w.mode = mode;
    w.target = target;
    w.question = question;
    w.note.clear();
    w.warn = false;
    Redraw();
}

// Writes bytes of a set, and says how it went. what: the change in words. more: a sentence to add.
bool Change(int set, const std::wstring& what, size_t offset, const void* bytes, size_t size, const std::wstring& more = L"")
{
    const bool game = InGame();
    const std::wstring who = NameOf(set);
    std::wstring err;
    if (!w.store.WritePersonal(set, offset, bytes, size, err)) {
        Log(L"玩家资料: %s（玩家 %d）%s —— 没有改成：%s", who.c_str(), set + 1, what.c_str(), err.c_str());
        Say(L"没有改成：" + err + L"。", true);
        return false;
    }
    Log(L"玩家资料: %s（玩家 %d）%s（%s）", who.c_str(), set + 1, what.c_str(), game ? L"运行中的游戏" : (L"存档 " + w.store.Path()).c_str());
    Say((game ? L"已改：" : L"已保存：") + who + L" · " + what + L"。" + more);
    return true;
}

void Choose(int row, int option)
{
    const Choice& choice = kChoices[row];
    const uint8_t* data = w.store.Personal(w.set);
    if (!data || option >= choice.count || data[choice.at] == option) return;
    const std::wstring what = std::wstring(choice.name) + L" = " + choice.options[option];
    if (row == ChoiceCursor) {
        // The game keeps this three times, for three kinds of match, and its own menu writes it like this: the
        // two assisted ways go into all three places, the other two only into the one of the ordinary match.
        const uint8_t bytes[3] = { (uint8_t)option, (uint8_t)option, (uint8_t)option };
        Change(w.set, what, choice.at, bytes, option <= 1 ? 3 : 1);
        return;
    }
    const uint8_t byte = (uint8_t)option;
    // The buttons of a set's own are the table that stands in the set, and that is made in the game. (With the
    // other two the game takes tables of its own and leaves that one alone, so it is still there afterwards.)
    Change(w.set, what, choice.at, &byte, 1, row == ChoiceCommands && option == 2 ? L"用的是这套资料自己存的按键，在游戏的「指令配置」里改。" : L"");
}

void Switch(int i)
{
    const uint8_t* data = w.store.Personal(w.set);
    if (!data) return;
    const bool on = data[kSwitches[i].at] == 0;
    const uint8_t byte = on ? 1 : 0;
    Change(w.set, std::wstring(kSwitches[i].name) + (on ? L" = 关" : L" = 开"), kSwitches[i].at, &byte, 1);
}

// Opens the list of what can stand at the cursor, below the box that shows it.
void PickCursorName()
{
    const HWND hwnd = w.hwnd;
    const uint8_t* data = w.store.Personal(w.set);
    if (!data) return;
    const int now = data[sysdata::kPdCursorName];
    HMENU menu = CreatePopupMenu();
    for (const auto& n : kCursorNames) AppendMenuW(menu, MF_STRING | (n.value == now ? MF_CHECKED : 0), n.value + 1, n.name);
    POINT at = { MulDiv((int)w.cursorNameBox.x, w.dpi, 96), MulDiv((int)(w.cursorNameBox.y + w.cursorNameBox.h + 2), w.dpi, 96) };
    ClientToScreen(hwnd, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    // The window may have been closed while the list was open.
    if (w.hwnd != hwnd || picked < 1) return;
    for (const auto& n : kCursorNames) {
        if (n.value != picked - 1) continue;
        data = w.store.Personal(w.set);
        if (!data || data[sysdata::kPdCursorName] == n.value) return;
        const uint8_t byte = (uint8_t)n.value;
        Change(w.set, std::wstring(L"光标名称 = ") + n.name, sysdata::kPdCursorName, &byte, 1);
    }
}

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// Puts a field for the name where the name stands.
void BeginRename()
{
    const Theme& t = ThemeFor(w.host.dark);
    const float k = w.dpi / 96.0f;
    w.editFont = CreateFontW(-MulDiv(11, w.dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, w.host.fontFamily.c_str());
    w.editBrush = CreateSolidBrush(RGB(t.card.GetR(), t.card.GetG(), t.card.GetB()));
    const std::wstring name = Named(w.set) ? NameOf(w.set) : L"";
    w.edit = CreateWindowExW(0, L"EDIT", name.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, (int)((kNameField.x + 10) * k),
        (int)((kNameField.y + 5) * k), (int)((kNameField.w - 20) * k), (int)((kNameField.h - 10) * k), w.hwnd, nullptr, w.host.inst, nullptr);
    if (!w.edit) {
        EndMode();
        return;
    }
    w.mode = ModeRename;
    SendMessageW(w.edit, WM_SETFONT, (WPARAM)w.editFont, TRUE);
    SendMessageW(w.edit, EM_SETLIMITTEXT, sysdata::kPdNameSize - 1, 0);
    SendMessageW(w.edit, EM_SETSEL, 0, -1);
    w.editProc = (WNDPROC)SetWindowLongPtrW(w.edit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SetFocus(w.edit);
    Say(Fmt(L"给玩家 %d 起个名字：回车确定，Esc 取消。留空就是不要名字。", w.set + 1));
}

// Takes the name that was typed. False when it cannot be one: the field then stays.
bool CommitRename()
{
    wchar_t typed[128] = {};
    GetWindowTextW(w.edit, typed, _countof(typed));
    std::wstring name;
    for (const wchar_t* p = typed; *p; p++)
        if (*p >= L' ') name += *p;
    while (!name.empty() && name.back() == L' ') name.pop_back();
    while (!name.empty() && name.front() == L' ') name.erase(name.begin());
    const std::string utf8 = ToUtf8(name);
    if (utf8.size() >= sysdata::kPdNameSize) {
        Say(Fmt(L"名字太长：游戏只留 %d 个字节，大约 %d 个汉字。", (int)sysdata::kPdNameSize - 1, (int)(sysdata::kPdNameSize - 1) / 3), true);
        return false;
    }
    const int set = w.set;
    const bool game = InGame();
    const std::wstring was = NameOf(set);
    EndMode();
    uint8_t bytes[sysdata::kPdNameSize] = {};
    memcpy(bytes, utf8.data(), utf8.size());
    const uint8_t* data = w.store.Personal(set);
    if (data && memcmp(data, bytes, sizeof bytes) == 0) {
        Say(L"名字没有变。");
        return true;
    }
    std::wstring err;
    if (!w.store.WritePersonal(set, 0, bytes, sizeof bytes, err)) {
        Log(L"玩家资料: 玩家 %d 改名「%s」→「%s」—— 没有改成：%s", set + 1, was.c_str(), name.c_str(), err.c_str());
        Say(L"没有改成：" + err + L"。", true);
        return true;
    }
    Log(L"玩家资料: 玩家 %d 改名「%s」→「%s」（%s）", set + 1, was.c_str(), name.c_str(), game ? L"运行中的游戏" : (L"存档 " + w.store.Path()).c_str());
    const std::wstring done = game ? L"已改：" : L"已保存：";
    if (name.empty()) Say(done + Fmt(L"玩家 %d 不再有名字，游戏里叫「数据 %d」。", set + 1, set + 1));
    else Say(done + Fmt(L"玩家 %d 的名字 = %s。", set + 1, name.c_str()));
    return true;
}

// Opens the list of the other sets below a button and returns the one that is picked; -1 for none.
int PickOtherSet(const Rc& below)
{
    const HWND hwnd = w.hwnd;
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < sysdata::kPersonals; i++) {
        const std::wstring item = Fmt(L"%d\t%s", i + 1, NameOf(i).c_str());
        // In two columns, as the list of the window.
        AppendMenuW(menu, MF_STRING | (i == w.set ? MF_GRAYED : 0) | (i == 16 ? MF_MENUBARBREAK : 0), i + 1, item.c_str());
    }
    POINT at = { MulDiv((int)below.x, w.dpi, 96), MulDiv((int)(below.y + below.h + 2), w.dpi, 96) };
    ClientToScreen(hwnd, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    // The window may have been closed while the list was open.
    return w.hwnd == hwnd && picked >= 1 && picked <= sysdata::kPersonals && picked - 1 != w.set ? picked - 1 : -1;
}

// The settings of the set that is shown go over those of another: which one is picked, then it is asked about.
void PickCopyTarget()
{
    const int target = PickOtherSet(kCopy);
    if (target < 0) return;
    Ask(ModeCopy, target, Fmt(L"把「%s」的设置复制给玩家 %d「%s」？它原来的设置会被盖掉，名字和个人战术不变。", NameOf(w.set).c_str(),
        target + 1, NameOf(target).c_str()));
}

// The set that is shown changes places with another: which one is picked, then it is asked about.
void PickSwapTarget()
{
    const int target = PickOtherSet(kSwap);
    if (target < 0) return;
    std::wstring question = Fmt(L"把玩家 %d「%s」和玩家 %d「%s」对调位置？两套资料整套互换。", w.set + 1, NameOf(w.set).c_str(), target + 1,
        NameOf(target).c_str());
    // Whoever plays with one of them right now has the other one in hand afterwards.
    if (UserOf(w.set) || UserOf(target)) question += L"正在用它们的手柄，手上的资料也跟着换。";
    Ask(ModeSwap, target, question);
}

// ---- sets as files: one, to hand it to somebody else; all 32, to carry them to another computer or to keep them

const wchar_t kFileFilter[] = L"PES 2021 玩家资料 · 一套 (*.pes21player)\0*.pes21player\0所有文件 (*.*)\0*.*\0";
const wchar_t kAllFileFilter[] = L"PES 2021 玩家资料 · 全部 32 套 (*.pes21players)\0*.pes21players\0所有文件 (*.*)\0*.*\0";
// Where the 32 sets are kept that an import of all of them replaced: in this program's own folder.
std::wstring BackupPath() { return AppDataDir() + L"\\players-before-import.pes21players"; }

// Asks for a file: one to write (with a name to begin with) or one to read. all: a file of all 32 sets.
// Empty when none was chosen.
std::wstring PickFile(bool save, const std::wstring& name, bool all)
{
    wchar_t path[MAX_PATH] = {};
    wcsncpy_s(path, name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = w.hwnd;
    ofn.lpstrFilter = all ? kAllFileFilter : kFileFilter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = _countof(path);
    ofn.lpstrDefExt = all ? L"pes21players" : L"pes21player";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST : OFN_FILEMUSTEXIST);
    const HWND hwnd = w.hwnd;
    const bool chosen = (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) != 0;
    // The window may have been closed while the box was open.
    return chosen && w.hwnd == hwnd ? std::wstring(path) : std::wstring();
}

// The last part of a path.
std::wstring FileName(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// Writes the set that is shown into a file of its own.
void Export()
{
    const int set = w.set;
    // The name of the set is the name of the file, without what a file name cannot have.
    std::wstring name = NameOf(set);
    for (wchar_t& ch : name)
        if (ch < L' ' || wcschr(L"\\/:*?\"<>|", ch)) ch = L'_';
    const std::wstring path = PickFile(true, name, false);
    if (path.empty()) return;
    const uint8_t* data = w.store.Personal(set);
    std::wstring err;
    if (!data || !sysdata::PersonalLooksRight(data, set)) err = L"这套个人数据的内容和预期的不一样";
    else SavePersonalFile(path, data, err);
    if (!err.empty()) {
        Log(L"玩家资料: 玩家 %d 导出到 %s —— 没有成：%s", set + 1, path.c_str(), err.c_str());
        Say(L"没有导出：" + err + L"。", true);
        return;
    }
    Log(L"玩家资料: %s（玩家 %d）导出到 %s", NameOf(set).c_str(), set + 1, path.c_str());
    Say(L"已导出：「" + NameOf(set) + L"」的名字、设置和个人战术 → " + FileName(path));
}

// Reads a set from a file and asks whether it is to take the place of the set that is shown.
void Import()
{
    const std::wstring path = PickFile(false, L"", false);
    if (path.empty()) return;
    std::vector<uint8_t> data;
    std::wstring err;
    if (!LoadPersonalFile(path, data, err)) {
        Log(L"玩家资料: 导入 %s —— 读不了：%s", path.c_str(), err.c_str());
        Say(L"没有导入：" + err + L"。", true);
        return;
    }
    const std::wstring name = FromUtf8((const char*)data.data(), sysdata::kPdNameSize);
    Ask(ModeImport, -1, Fmt(L"把文件里的%s导入到玩家 %d「%s」？它的名字、设置和个人战术都会被换掉。",
        name.empty() ? L"资料（没有名字）" : (L"「" + name + L"」").c_str(), w.set + 1, NameOf(w.set).c_str()));
    w.imported.swap(data);
    w.importedFrom = path;
}

// Writes all 32 sets into one file.
void ExportAll()
{
    const std::wstring path = PickFile(true, L"PES2021 玩家资料", true);
    if (path.empty()) return;
    std::wstring err;
    const uint8_t* sets = w.store.AllPersonalNow(err);
    if (sets) SaveAllPersonalFile(path, sets, err);
    if (!err.empty()) {
        Log(L"玩家资料: 全部导出到 %s —— 没有成：%s", path.c_str(), err.c_str());
        Say(L"没有导出：" + err + L"。", true);
        return;
    }
    int named = 0;
    for (int i = 0; i < sysdata::kPersonals; i++) named += Named(i) ? 1 : 0;
    Log(L"玩家资料: 全部 32 套（%d 套有名字）导出到 %s", named, path.c_str());
    Say(L"已导出：全部 32 套的名字、设置和个人战术 → " + FileName(path));
}

// Reads all 32 sets from a file and asks whether they are to take the place of the ones there are.
void ImportAll()
{
    const std::wstring path = PickFile(false, L"", true);
    if (path.empty()) return;
    std::vector<uint8_t> data;
    std::wstring err;
    if (!LoadAllPersonalFile(path, data, err)) {
        Log(L"玩家资料: 全部导入 %s —— 读不了：%s", path.c_str(), err.c_str());
        Say(L"没有导入：" + err + L"。", true);
        return;
    }
    // What the file holds, so that it can be told from another one: how many sets have a name, and the first.
    int named = 0;
    std::wstring first;
    for (int i = 0; i < sysdata::kPersonals; i++) {
        const std::wstring name = FromUtf8((const char*)&data[i * sysdata::kPersonalSize], sysdata::kPdNameSize);
        if (name.empty()) continue;
        if (!named) first = name.size() > 10 ? name.substr(0, 10) + L"…" : name;
        named++;
    }
    Ask(ModeImportAll, -1, L"把文件里的 32 套全部导入？现在的 32 套（名字、设置、个人战术）都会被换掉。" +
        (named ? Fmt(L"文件里起了名字的有 %d 套，头一套是「%s」。", named, first.c_str()) : std::wstring(L"文件里的都没有名字。")));
    w.imported.swap(data);
    w.importedFrom = path;
}

// "Yes" to what was asked.
void Confirm()
{
    if (w.mode == ModeRename) {
        CommitRename();
        return;
    }
    const int mode = w.mode, set = w.set, target = w.target;
    const bool game = InGame();
    const std::vector<uint8_t> imported = w.imported;
    const std::wstring importedFrom = w.importedFrom;
    EndMode();
    uint8_t bytes[sysdata::kPdSettingsSize];
    std::wstring err;
    const std::wstring done = game ? L"已改：" : L"已保存：", where = game ? L"运行中的游戏" : L"存档 " + w.store.Path();
    if (mode == ModeReset) {
        memcpy(bytes, sysdata::kPdDefaults, sizeof bytes);
        Change(set, L"设置恢复成默认", sysdata::kPdSettings, bytes, sizeof bytes);
    } else if (mode == ModeCopy && target >= 0) {
        const uint8_t* data = w.store.Personal(set);
        if (!data) return;
        const std::wstring from = NameOf(set);
        memcpy(bytes, data + sysdata::kPdSettings, sizeof bytes);       // before the write: that reads the data anew
        Change(target, L"设置改成和「" + from + L"」一样", sysdata::kPdSettings, bytes, sizeof bytes);
    } else if (mode == ModeSwap && target >= 0) {
        const std::wstring one = NameOf(set), other = NameOf(target);
        if (!w.store.SwapPersonal(set, target, err)) {
            Log(L"玩家资料: 玩家 %d 和玩家 %d 对调 —— 没有成：%s", set + 1, target + 1, err.c_str());
            Say(L"没有对调：" + err + L"。", true);
            return;
        }
        Log(L"玩家资料: 玩家 %d「%s」和玩家 %d「%s」对调了位置（%s）", set + 1, one.c_str(), target + 1, other.c_str(), where.c_str());
        // The set that was shown is shown on: it is in the other place now.
        w.set = target;
        Say(done + Fmt(L"「%s」现在是玩家 %d，「%s」是玩家 %d。", one.c_str(), target + 1, other.c_str(), set + 1));
    } else if (mode == ModeImport && imported.size() == sysdata::kPersonalSize) {
        if (!w.store.ImportPersonal(set, imported.data(), err)) {
            Log(L"玩家资料: %s 导入到玩家 %d —— 没有成：%s", importedFrom.c_str(), set + 1, err.c_str());
            Say(L"没有导入：" + err + L"。", true);
            return;
        }
        Log(L"玩家资料: %s 导入到玩家 %d（%s）", importedFrom.c_str(), set + 1, where.c_str());
        Say(done + Fmt(L"玩家 %d 现在是文件里的「%s」。", set + 1, NameOf(set).c_str()));
    } else if (mode == ModeImportAll && imported.size() == sysdata::kPersonals * sysdata::kPersonalSize) {
        // This replaces everything, so what there is now is kept first, in a file of the same kind.
        const std::wstring backup = BackupPath();
        const uint8_t* now = w.store.AllPersonalNow(err);
        if (now) SaveAllPersonalFile(backup, now, err);
        if (!err.empty()) {
            Log(L"玩家资料: 全部导入 %s —— 导入前的备份（%s）没有存成，没有导入：%s", importedFrom.c_str(), backup.c_str(), err.c_str());
            Say(L"没有导入：导入前的备份没有存成（" + err + L"）。", true);
            return;
        }
        if (!w.store.ImportAllPersonal(imported.data(), err)) {
            Log(L"玩家资料: 全部导入 %s —— 没有成：%s", importedFrom.c_str(), err.c_str());
            Say(L"没有导入：" + err + L"。", true);
            return;
        }
        Log(L"玩家资料: %s 里的 32 套全部导入（%s）；原来的 32 套存在 %s", importedFrom.c_str(), where.c_str(), backup.c_str());
        Say(done + L"32 套都换成了文件里的；原来的已备份（" + FileName(backup) + L"）。");
    }
}

void Activate(int id)
{
    if (id == P_OK) {
        Confirm();
        return;
    }
    // Anything else leaves what was being asked.
    if (w.mode != ModeNone) {
        EndMode();
        Say(L"");
        if (id == P_CANCEL) return;
    }
    if (id == P_CLOSE) {
        DestroyWindow(w.hwnd);
        return;
    }
    if (w.store.Where() == SystemStore::None) return;
    if (id >= P_SET && id < P_SET + sysdata::kPersonals) {
        w.set = id - P_SET;
        if (!w.warn) w.note.clear();
    } else if (id >= P_CHOICE && id < P_CHOICE + 10 * (int)_countof(kChoices)) {
        Choose((id - P_CHOICE) / 10, (id - P_CHOICE) % 10);
    } else if (id >= P_SWITCH && id < P_SWITCH + (int)_countof(kSwitches)) {
        Switch(id - P_SWITCH);
    } else if (id == P_CURSORNAME) {
        PickCursorName();
    } else if (id == P_RENAME) {
        BeginRename();
    } else if (id == P_COPY) {
        PickCopyTarget();
    } else if (id == P_SWAP) {
        PickSwapTarget();
    } else if (id == P_EXPORT) {
        Export();
    } else if (id == P_IMPORT) {
        Import();
    } else if (id == P_EXPORTALL) {
        ExportAll();
    } else if (id == P_IMPORTALL) {
        ImportAll();
    } else if (id == P_RESET) {
        const uint8_t* data = w.store.Personal(w.set);
        if (data && memcmp(data + sysdata::kPdSettings, sysdata::kPdDefaults, sysdata::kPdSettingsSize) == 0) {
            Say(L"「" + NameOf(w.set) + L"」的设置本来就是默认的。");
            return;
        }
        Ask(ModeReset, -1, L"把「" + NameOf(w.set) + L"」的设置恢复成默认？名字和个人战术不变。");
    }
}

// The field of the name: Enter takes what was typed, Esc leaves it.
LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const WNDPROC before = w.editProc;
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        // Either may take the field away, with this function in the middle of it: nothing of it is used afterwards.
        if (wp == VK_RETURN) Confirm();
        else Activate(P_CANCEL);
        return 0;
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == L'\n' || wp == 27)) return 0;       // no beep for the two keys
    return before ? CallWindowProcW(before, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- drawing

void DrawCard(Canvas& c, const Rc& r)
{
    c.Fill(r.x, r.y, r.w, r.h, 10, c.t.card);
    c.Stroke(r.x, r.y, r.w, r.h, 10, c.t.line);
}

void DrawButton(Canvas& c, const Rc& r, const wchar_t* text, int id, bool primary = false)
{
    const Theme& t = c.t;
    const bool hot = w.hover == id, down = hot && w.pressed == id;
    if (primary) {
        c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.primaryDown : hot ? t.primaryHover : t.primary);
        c.Text(text, r.x, r.y, r.w, r.h, t.onPrimary, Canvas::Center, true);
    } else {
        c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
        c.Stroke(r.x, r.y, r.w, r.h, 8, t.line);
        c.Text(text, r.x, r.y, r.w, r.h, t.text, Canvas::Center);
    }
    w.hits.push_back({ r, id });
}

// The left half of a row of a card: what the row is about and, under it, a remark in small print. Returns the row's top.
float DrawRow(Canvas& c, const Rc& card, int row, const wchar_t* label, const wchar_t* remark = nullptr)
{
    const float y = card.y + row * kRow;
    if (row > 0) c.Fill(card.x + 1, y, card.w - 2, 96.0f / w.dpi, 0, c.t.line);     // one pixel
    if (!remark) {
        c.Text(label, card.x + 14, y, 130, kRow, c.t.text);
    } else {
        c.Text(label, card.x + 14, y + 5, 130, 19, c.t.text);
        c.Text(remark, card.x + 14, y + 23, 130, 16, c.t.mute, Canvas::Left, false, 8);
    }
    return y;
}

// One choice of several, ending at `right`. chosen: the value that stands in the set.
void DrawChoice(Canvas& c, float right, float y, int row, int chosen)
{
    const Theme& t = c.t;
    const Choice& choice = kChoices[row];
    const float each = choice.each;
    const Rc box = { right - (choice.count * (each + 2) + 2), y, choice.count * (each + 2) + 2, 30 };
    c.Fill(box.x, box.y, box.w, box.h, 8, t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
    for (int i = 0; i < choice.count; i++) {
        const Rc r = { box.x + 2 + i * (each + 2), box.y + 2, each, box.h - 4 };
        const int id = P_CHOICE + 10 * row + i;
        const bool on = chosen == i, hot = w.hover == id, down = hot && w.pressed == id;
        if (on) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.primaryDown : t.primary);
        else if (hot) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.btnDown : t.btnHover);
        c.Text(choice.options[i], r.x, r.y, r.w, r.h, on ? t.onPrimary : t.text, Canvas::Center, on);
        w.hits.push_back({ r, id });
    }
}

void DrawList(Canvas& c)
{
    const Theme& t = c.t;
    for (int i = 0; i < sysdata::kPersonals; i++) {
        const Rc r = SetRow(i);
        const int id = P_SET + i, user = UserOf(i);
        const bool chosen = w.set == i;
        if (chosen) {
            c.Fill(r.x, r.y, r.w, r.h, 7, t.sel);
            c.Fill(r.x, r.y + 5, 3, 16, 1.5f, t.primary);
        } else if (w.hover == id) {
            c.Fill(r.x, r.y, r.w, r.h, 7, t.hover);
        }
        c.Text(Fmt(L"%d", i + 1), r.x + 6, r.y, 20, r.h, t.mute, Canvas::Right, false, 8.5f);
        // A set nobody has touched stays in the background.
        c.Text(NameOf(i), r.x + 31, r.y, user ? 86.0f : 108.0f, r.h, Touched(i) ? t.text : t.mute, Canvas::Left, chosen);
        if (user) {
            c.Fill(r.x + 120, r.y + 4, 18, 18, 5, t.live);
            c.Text(Fmt(L"%d", user), r.x + 120, r.y + 4, 18, 18, t.onLive, Canvas::Center, true, 8);
        }
        w.hits.push_back({ r, id });
    }
}

void DrawHead(Canvas& c)
{
    const Theme& t = c.t;
    if (w.mode == ModeRename) {
        // The field stands in this frame.
        c.Fill(kNameField.x, kNameField.y, kNameField.w, kNameField.h, 8, t.card);
        c.Stroke(kNameField.x, kNameField.y, kNameField.w, kNameField.h, 8, t.primary);
        DrawButton(c, kNameYes, L"确定", P_OK, true);
        DrawButton(c, kNameNo, L"取消", P_CANCEL);
        return;
    }
    const std::wstring name = NameOf(w.set), number = Fmt(L"玩家 %d", w.set + 1);
    const float nameWidth = std::min(c.TextWidth(name, true, 13) + 8, 260.0f);
    c.Text(name, kHeadX, 9, nameWidth, 44, t.text, Canvas::Left, true, 13);
    float x = kHeadX + nameWidth + 8;
    const float numberWidth = c.TextWidth(number) + 8;
    c.Text(number, x, 11, numberWidth, 44, t.sub);
    x += numberWidth + 6;
    const int user = UserOf(w.set);
    const std::wstring uses = Fmt(L"控制器 %d 正在使用", user);
    const float pill = c.TextWidth(uses, false, 8.5f) + 32;
    if (user && x + pill <= kRename.x - 8) {
        c.Fill(x, 20, pill, 22, 11, t.liveBg);
        c.Dot(x + 12, 31, 3.5f, t.live);
        c.Text(uses, x + 21, 20, pill - 24, 22, t.liveText, Canvas::Left, false, 8.5f);
    }
    if (w.mode == ModeNone) {
        DrawButton(c, kRename, L"改名", P_RENAME);
        DrawButton(c, kCopy, L"复制到…", P_COPY);
        DrawButton(c, kSwap, L"交换位置…", P_SWAP);
        DrawButton(c, kReset, L"恢复默认", P_RESET);
        DrawButton(c, kExport, L"导出…", P_EXPORT);
        DrawButton(c, kImport, L"导入…", P_IMPORT);
    } else {
        // What is asked, with "yes" and "no" behind it.
        c.Text(w.question, kHeadX, kActY - 3, kYes.x - 12 - kHeadX, 36, t.warn, Canvas::Left, false, 8.5f, true);
        DrawButton(c, kYes, L"确定", P_OK, true);
        DrawButton(c, kNo, L"取消", P_CANCEL);
    }
}

void DrawSet(Canvas& c)
{
    const Theme& t = c.t;
    const uint8_t* data = w.store.Personal(w.set);
    if (!data) return;

    // how this player plays
    DrawCard(c, kCardA);
    for (int row = 0; row < ChoicesLeft; row++) {
        const int value = data[kChoices[row].at];
        const wchar_t* remark = nullptr;
        if (row == ChoiceCommands) remark = value == 0 ? L"□ 射门 · ○ 长传" : value == 1 ? L"○ 射门 · □ 长传" : L"按键在游戏里设置";
        const float y = DrawRow(c, kCardA, row, kChoices[row].name, remark);
        DrawChoice(c, kCardA.x + kCardA.w - 14, y + 7, row, value);
    }

    // what this player sees
    DrawCard(c, kCardB);
    const float right = kCardB.x + kCardB.w - 14;
    float y = DrawRow(c, kCardB, 0, kChoices[ChoiceCursor].name);
    DrawChoice(c, right, y + 7, ChoiceCursor, data[sysdata::kPdCursor]);

    y = DrawRow(c, kCardB, 1, L"光标名称");
    const Rc box = { right - 136, y + 7, 136, 30 };
    const bool hot = w.hover == P_CURSORNAME, down = hot && w.pressed == P_CURSORNAME;
    // 0 is the name of the online account, which the game writes "玩家姓名": one character away from "玩家名称".
    std::wstring shown = data[sysdata::kPdCursorName] == 0 ? L"线上 ID" : Fmt(L"%d", (int)data[sysdata::kPdCursorName]);
    for (const auto& n : kCursorNames)
        if (n.value == data[sysdata::kPdCursorName]) shown = n.name;
    c.Fill(box.x, box.y, box.w, box.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
    c.Text(shown, box.x + 10, box.y, box.w - 36, box.h, t.text);
    c.Chevron(box.x + box.w - 17, box.y + box.h / 2, false, t.glyph);
    w.hits.push_back({ box, P_CURSORNAME });
    w.cursorNameBox = box;

    for (int i = 0; i < (int)_countof(kSwitches); i++) {
        y = DrawRow(c, kCardB, 2 + i, kSwitches[i].name);
        const Rc r = { right - 36, y + 12, 36, 20 };
        c.Toggle(r.x, r.y, data[kSwitches[i].at] == 0);
        w.hits.push_back({ { r.x - 8, r.y - 8, r.w + 16, r.h + 16 }, P_SWITCH + i });
    }

    // the three game plans saved with this set: shown, not changed here
    DrawCard(c, kPlans);
    c.Text(L"个人战术", kPlans.x + 14, kPlans.y + 8, 120, 24, t.text);
    c.Text(L"和这套资料存在一起的三套战术，这里只显示", kPlans.x + 14, kPlans.y + 30, 400, 16, t.mute, Canvas::Left, false, 8);
    for (int i = 0; i < sysdata::kPdPlanCount; i++) {
        const float x = kPlans.x + 14 + i * 186.0f;
        const std::wstring team = PlanTeam(w.set, i);
        c.Fill(x, kPlans.y + 50, 178, 22, 6, t.badge);
        c.Text(Fmt(L"%d", i + 1), x + 8, kPlans.y + 50, 14, 22, t.mute, Canvas::Left, false, 8.5f);
        c.Text(team.empty() ? L"空" : team, x + 26, kPlans.y + 50, 146, 22, team.empty() ? t.mute : t.text, Canvas::Left, false, 8.5f);
    }
}

void Paint(HDC dc)
{
    Canvas c(dc, w.dpi, ThemeFor(w.host.dark), w.host.fontFamily);
    const Theme& t = c.t;
    const SystemStore::Source where = w.store.Where();
    w.hits.clear();
    c.Fill(0, 0, kW, kH, 0, t.win);

    DrawCard(c, kList);
    std::wstring hint;
    if (where == SystemStore::None) {
        const Rc card = { kHeadX, kCardA.y, kW - 12 - kHeadX, 2 * kRow };
        DrawCard(c, card);
        c.Text(w.store.Problem(), card.x + 14, card.y + 14, card.w - 28, card.h - 28, t.sub, Canvas::Left, false, 9, true);
    } else {
        DrawList(c);
        DrawHead(c);
        DrawSet(c);
        if (where == SystemStore::Game) {
            // what the green marks in the list are
            c.Fill(16, 499, 14, 14, 4, t.live);
            c.Text(L"2", 16, 499, 14, 14, t.onLive, Canvas::Center, true, 7);
            c.Text(L"正在用这套资料的控制器", 36, 496, 260, 20, t.mute, Canvas::Left, false, 8);
            hint = L"改动立刻写进运行中的游戏，下一场比赛起生效；游戏回到菜单时自己存档。";
        } else {
            // Which save, when it is not plain: by the end of the account's number.
            const std::wstring account = w.store.Account();
            hint = L"游戏没在运行：改动直接写进存档" + (account.size() > 4 ? L"（账号 …" + account.substr(account.size() - 4) + L"）" : std::wstring()) +
                   L"，下次启动游戏时生效。";
        }
    }

    c.Text(w.note, kHeadX, kNoteY, kW - 12 - kHeadX, 20, w.warn ? t.warn : t.sub);
    c.Text(hint, 14, kClose.y, kExportAll.x - 14 - 12, kClose.h, t.mute, Canvas::Left, false, 8.5f, true);
    if (where != SystemStore::None) {
        DrawButton(c, kExportAll, L"全部导出…", P_EXPORTALL);
        DrawButton(c, kImportAll, L"全部导入…", P_IMPORTALL);
    }
    DrawButton(c, kClose, L"关闭", P_CLOSE);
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

// ---------------------------------------------------------------- pointing

int HitTest(float x, float y)
{
    for (size_t i = w.hits.size(); i-- > 0;)
        if (w.hits[i].r.Has(x, y)) return w.hits[i].id;
    return P_NONE;
}

void OnPointer(HWND hwnd, UINT msg, LPARAM lp)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / w.dpi, y = GET_Y_LPARAM(lp) * 96.0f / w.dpi;
    const int before = w.hover, beforePressed = w.pressed;
    int clicked = P_NONE;
    switch (msg) {
    case WM_MOUSEMOVE:
        w.hover = HitTest(x, y);
        if (!w.tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            w.tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        w.hover = P_NONE;
        w.tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        w.hover = w.pressed = HitTest(x, y);
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
        w.hover = HitTest(x, y);
        if (w.pressed && w.hover == w.pressed) clicked = w.pressed;
        w.pressed = P_NONE;
        if (GetCapture() == hwnd) ReleaseCapture();
        break;
    }
    if (clicked) Activate(clicked);
    if (!w.hwnd) return;        // that was "close"
    if (clicked || w.hover != before || w.pressed != beforePressed) {
        InvalidateRect(hwnd, nullptr, FALSE);
        // At once: the list of what is where has to fit what the next click sees.
        if (clicked) UpdateWindow(hwnd);
    }
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        w.hwnd = hwnd;
        w.dpi = (int)GetDpiForWindow(hwnd);
        ApplyTitleBar(hwnd, ThemeFor(w.host.dark));
        SetTimer(hwnd, T_REFRESH, 500, nullptr);
        return 0;
    case WM_DPICHANGED: {
        // The field of a name is laid out for the old size: it is left rather than moved.
        if (w.mode == ModeRename) Activate(P_CANCEL);
        w.dpi = HIWORD(wp);
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Redraw();
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintWindow(hwnd);
        return 0;
    case WM_CTLCOLOREDIT:
        if ((HWND)lp == w.edit && w.editBrush) {
            const Theme& t = ThemeFor(w.host.dark);
            SetTextColor((HDC)wp, RGB(t.text.GetR(), t.text.GetG(), t.text.GetB()));
            SetBkColor((HDC)wp, RGB(t.card.GetR(), t.card.GetG(), t.card.GetB()));
            return (LRESULT)w.editBrush;
        }
        break;
    case WM_SETFOCUS:
        // The keyboard belongs to the field of the name while there is one.
        if (w.edit) SetFocus(w.edit);
        return 0;
    case WM_TIMER:
        // The game changes these sets too, in its own menus; and it starts and ends.
        if (wp == T_REFRESH) Refresh();
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        OnPointer(hwnd, msg, lp);
        return 0;
    case WM_KEYDOWN:
        // Esc: "no" to what is being asked; with nothing asked it closes the window.
        if (wp == VK_ESCAPE) {
            if (w.mode != ModeNone) Activate(P_CANCEL);
            else DestroyWindow(hwnd);
            return 0;
        }
        if (wp == VK_RETURN && w.mode != ModeNone) {
            Confirm();
            return 0;
        }
        break;
    case WM_DESTROY:
        Log(L"玩家资料窗口: 关闭");
        KillTimer(hwnd, T_REFRESH);
        w.hwnd = nullptr;       // first: EndMode then leaves the keyboard alone
        EndMode();
        w.hover = w.pressed = P_NONE;
        w.tracking = false;
        w.hits.clear();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void ShowPlayerData(const PlayersHost& host)
{
    if (w.hwnd) {
        // Asked for with another player in mind: the open window goes over to that one.
        if (host.first >= 0 && host.first < sysdata::kPersonals && host.first != w.set && w.mode == ModeNone) {
            w.set = host.first;
            if (!w.warn) w.note.clear();
            Redraw();
        }
        SetForegroundWindow(w.hwnd);
        return;
    }
    if (!host.owner) return;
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
    w.host = host;
    w.note.clear();
    w.warn = false;
    w.mode = ModeNone;
    w.target = -1;
    for (int& u : w.user) u = -1;
    if (host.inUse) host.inUse(w.user);
    w.store.Init(host.live, host.settingsFile);
    w.store.Refresh();
    // The set to begin with: the one that was asked for, else one that somebody plays with right now, else the
    // one the game itself takes first.
    w.set = -1;
    if (host.first >= 0 && host.first < sysdata::kPersonals) w.set = host.first;
    for (int c = 0; c < 8 && w.set < 0; c++)
        if (w.user[c] >= 0 && w.user[c] < sysdata::kPersonals) w.set = w.user[c];
    if (w.set < 0) w.set = w.store.Word(0) < (uint32_t)sysdata::kPersonals ? (int)w.store.Word(0) : 0;
    Log(L"玩家资料窗口: 打开（%s）", w.store.Where() == SystemStore::Game ? L"运行中的游戏" :
        w.store.Where() == SystemStore::File ? (L"存档 " + w.store.Path()).c_str() : w.store.Problem().c_str());

    // The field of a name is a window inside this one: the drawing leaves its place alone.
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, exStyle = WS_EX_DLGMODALFRAME;
    const int dpi = (int)GetDpiForWindow(host.owner);
    RECT rc = { 0, 0, MulDiv((int)kW, dpi, 96), MulDiv((int)kH, dpi, 96) };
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
    HWND hwnd = CreateWindowExW(exStyle, kClass, L"玩家资料", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
}

void PlayerDataTheme(bool dark)
{
    if (w.host.dark == dark) return;
    w.host.dark = dark;
    if (!w.hwnd) return;
    // The field of a name has the colours of the other theme: it is left.
    if (w.mode == ModeRename) Activate(P_CANCEL);
    ApplyTitleBar(w.hwnd, ThemeFor(dark));
    Redraw();
}
