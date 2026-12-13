// The "system settings" window. Drawn by the program itself like the others (draw.h), in the frame of the windows
// of options.cpp: tabs, a card per page, a line about what just happened, a line about where a change goes.
#include "syswin.h"
#include "draw.h"
#include "log.h"
#include "sysdata.h"
#include <windowsx.h>

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.System";
enum : UINT_PTR { T_REFRESH = 1 };

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi
const float kW = 480, kH = 478;
const float kRow = 44;                          // a row of a form
const float kSlider = 36;                       // a row with a volume
const float kCardX = 12, kCardW = kW - 24;
const float kLeft = 26, kRight = kW - 26;
const float kPageTop = 50;                      // below the tabs
const Rc kTrack = { 172, 0, 216, 0 };           // a volume's track: where it begins and how long it is

// Things that can be pointed at.
enum {
    S_NONE = 0, S_CLOSE, S_RESET, S_VIBRATION, S_LANGUAGE, S_PLACE, S_CAMERA,
    S_TAB = 10,             // + Page
    S_RADAR = 20,           // + 0 at the bottom, 1 half transparent, 2 off
    S_SPEED = 30,           // + 0..4
    S_SHOWN = 40,           // + 0..5, in the order of kShown
    S_HOME = 50,            // + 0..9: the radar colour of the home team
    S_AWAY = 60,            // the same for the away team
    S_VOLUME = 70,          // + 0..6, in the order of kVolumeNames
    S_CAMSLIDER = 80,       // + 0 zoom, 1 height, 2 angle of the camera that is shown
};
static_assert(S_CAMERA < S_TAB, "the things that stand alone have to stay below the first group");
enum Page { PageScreen, PageSound, PageMatch, PageCount };

const wchar_t* const kColourNames[sysdata::kRadarColours] = { L"预设", L"白", L"黑", L"黄", L"橙", L"红", L"粉", L"紫", L"蓝", L"绿" };
const unsigned kColourRgb[sysdata::kRadarColours] = { 0, 0xFFFFFF, 0x1B1B1F, 0xF5D90A, 0xF08C00, 0xE03131, 0xF06595, 0x7950F2, 0x1C7ED6, 0x2F9E44 };
const wchar_t* const kVolumeNames[sysdata::kVolumes] = { L"菜单音效", L"菜单音乐", L"实况解说", L"观众", L"球场广播", L"球场音乐", L"场上音效" };
// What can be hidden on the match screen, in the order it is laid out: two to a row.
const struct {
    const wchar_t* name;
    size_t at;
} kShown[6] = {
    { L"球员姓名框", sysdata::kNameBox }, { L"力度条显示", sysdata::kGauge }, { L"光标", sysdata::kCursor },
    { L"体力计量表", sysdata::kStamina }, { L"时间和比分", sysdata::kClock }, { L"操作指南", sysdata::kGuide },
};

struct Win {
    SystemHost host;
    HWND hwnd = nullptr;
    int dpi = 96;
    int page = PageScreen;
    SystemStore store;

    struct Hit {
        Rc r;
        int id;
    };
    std::vector<Hit> hits;              // what the last paint put where
    int hover = S_NONE, pressed = S_NONE;
    bool tracking = false;
    int drag = -1;                      // the slider that is held (S_VOLUME + i or S_CAMSLIDER + i), -1 = none
    int dragValue = 0;                  // ... and where it is held: written when it is let go

    std::wstring note;                  // one line about what just happened
    bool warn = false;                  // ... and it is a complaint
    bool soundChanged = false;          // a volume was changed in the running game, which does not make it heard yet
    bool cameraHeld = false;            // the last change of the camera could not be given to the match that is going on

    Rc languageBox = {};                // where the language is shown: its list opens below
    int place = 0;                      // which of the game's seven camera sets is shown
    int placeInUse = -1;                // ... and which one the running game uses right now, -1 = not known
    Rc placeBox = {}, cameraBox = {};   // where the set and its camera are shown: their lists open below
    std::wstring folder;                // the game folder that `installed` was made for
    bool installed[16] = {};            // by kLanguages: the game has that commentary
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
bool ResetOn() { return w.host.radarReset && w.host.radarReset(); }

// Which commentaries the game has. Looked up when the folder of the game becomes known or changes.
void FindLanguages()
{
    std::wstring folder = w.store.GameFolder();
    if (folder.empty() && w.host.gameFolder) folder = w.host.gameFolder();
    if (folder == w.folder) return;
    w.folder = folder;
    for (int i = 0; i < 16; i++) w.installed[i] = sysdata::CommentaryInstalled(folder, sysdata::kLanguages[i]);
    Redraw();
}

// Looks at the data again; the window is drawn anew when it changed.
void Refresh()
{
    if (w.store.Refresh()) Redraw();
    const int inUse = w.store.CameraPlace();
    if (inUse != w.placeInUse) {
        w.placeInUse = inUse;
        Redraw();
    }
    FindLanguages();
}

// ---------------------------------------------------------------- what a click does

// Writes bytes where the data is, and says how it went. what: the change in words. more: a sentence to add.
bool Change(const std::wstring& what, size_t offset, const void* bytes, size_t size, const std::wstring& more = L"")
{
    const bool game = InGame();
    std::wstring err;
    if (!w.store.Write(offset, bytes, size, err)) {
        Log(L"系统设置: %s —— 没有改成：%s", what.c_str(), err.c_str());
        Say(L"没有改成：" + err + L"。", true);
        return false;
    }
    Log(L"系统设置: %s（%s）", what.c_str(), game ? L"运行中的游戏" : (L"存档 " + w.store.Path()).c_str());
    Say((game ? L"已改：" : L"已保存：") + what + L"。" + more);
    return true;
}

bool ChangeByte(const std::wstring& what, size_t offset, int value, const std::wstring& more = L"")
{
    if (w.store.Byte(offset) == value) return true;     // it is like that already
    const uint8_t byte = (uint8_t)value;
    return Change(what, offset, &byte, 1, more);
}

void SetVolume(int i, int value)
{
    if (w.store.Byte(sysdata::kVolume + i) == value) return;
    const bool game = InGame();
    if (ChangeByte(Fmt(L"%s = %d", kVolumeNames[i], value), sysdata::kVolume + i, value) && game) w.soundChanged = true;
}

// ---- the cameras

const wchar_t* const kSliderNames[sysdata::kCameraSliders] = { L"缩放", L"高度", L"角度" };

// Makes the camera set that is shown what `set` says, and says how it went. what: the change in words.
void WriteCamera(const uint8_t* set, const std::wstring& what)
{
    const bool game = InGame();
    const int place = w.place;
    std::wstring err;
    sysdata::CameraShown shown = sysdata::CameraNoMatch;
    if (!w.store.WriteCamera(place, set, err, &shown)) {
        Log(L"系统设置: 镜头（%s）%s —— 没有改成：%s", sysdata::kCameraPlaces[place], what.c_str(), err.c_str());
        Say(L"没有改成：" + err + L"。", true);
        return;
    }
    // A match that is going on with this set shows the change at once when it could be given it; when not, the
    // line at the bottom of the page says what to do.
    const bool inUse = game && place == w.store.CameraPlace();
    w.cameraHeld = inUse && shown == sysdata::CameraNotShown;
    Log(L"系统设置: 镜头（%s）%s（%s%s）", sysdata::kCameraPlaces[place], what.c_str(), game ? L"运行中的游戏" : (L"存档 " + w.store.Path()).c_str(),
        !inUse ? L"" : shown == sysdata::CameraShownNow ? L"，正在踢的比赛也换了" : shown == sysdata::CameraNotShown ? L"，正在踢的比赛没能直接换" : L"");
    Say((game ? L"已改：镜头" : L"已保存：镜头") + what + L"。");
}

void SetCamera(int type)
{
    const uint8_t* now = w.store.Camera(w.place);
    if (!now || type < 0 || type >= sysdata::kCameraTypes || now[sysdata::kCamType] == type) return;
    uint8_t set[sysdata::kCameraSize];
    memcpy(set, now, sizeof set);
    set[sysdata::kCamType] = (uint8_t)type;
    // One that is made from another is on the list because it has been made; the game writes that down again.
    if (sysdata::kCameraKinds[type].own >= 0) set[sysdata::kCamMade + sysdata::kCameraKinds[type].own] = 1;
    WriteCamera(set, std::wstring(L"类型 = ") + sysdata::kCameraKinds[type].name);
}

void SetCameraValue(int slider, int value)
{
    const uint8_t* now = w.store.Camera(w.place);
    if (!now || sysdata::CameraValue(now, slider) < 0 || sysdata::CameraValue(now, slider) == value) return;
    uint8_t set[sysdata::kCameraSize];
    memcpy(set, now, sizeof set);
    if (!sysdata::CameraSetValue(set, slider, value)) return;
    // Changing a value of a camera with fixed values makes another camera of it, as in the game.
    std::wstring what = Fmt(L"%s = %d", kSliderNames[slider], value);
    if (set[sysdata::kCamType] != now[sysdata::kCamType])
        what += std::wstring(L"（类型换成「") + sysdata::kCameraKinds[set[sysdata::kCamType]].name + L"」）";
    WriteCamera(set, what);
}

// Opens a list below a box and returns what was picked in it: the number given with the item, 0 for nothing.
// The window may be gone when this returns.
int PickBelow(const Rc& box, HMENU menu)
{
    const HWND hwnd = w.hwnd;
    POINT at = { MulDiv((int)box.x, w.dpi, 96), MulDiv((int)(box.y + box.h + 2), w.dpi, 96) };
    ClientToScreen(hwnd, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    return w.hwnd == hwnd ? picked : 0;
}

// The seven kinds of match the game keeps a camera for.
void PickPlace()
{
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < sysdata::kCameraSets; i++) {
        const std::wstring item = std::wstring(sysdata::kCameraPlaces[i]) + (i == w.placeInUse ? L"（游戏现在用的）" : L"");
        AppendMenuW(menu, MF_STRING | (i == w.place ? MF_CHECKED : 0), i + 1, item.c_str());
    }
    const int picked = PickBelow(w.placeBox, menu);
    if (picked < 1 || picked > sysdata::kCameraSets || picked - 1 == w.place) return;
    w.place = picked - 1;
    if (!w.warn) w.note.clear();
    Redraw();
}

// The cameras the game offers for the set that is shown, in the order of the game's list.
void PickCamera()
{
    const uint8_t* set = w.store.Camera(w.place);
    if (!set) return;
    const int now = set[sysdata::kCamType];
    HMENU menu = CreatePopupMenu();
    for (int type : sysdata::kCameraOrder)
        if (type == now || sysdata::CameraOffered(set, w.place, type))
            AppendMenuW(menu, MF_STRING | (type == now ? MF_CHECKED : 0), type + 1, sysdata::kCameraKinds[type].name);
    const int picked = PickBelow(w.cameraBox, menu);
    if (picked >= 1) SetCamera(picked - 1);
}

void SetRadarReset(bool on)
{
    if (!w.host.setRadarReset) return;
    w.host.setRadarReset(on);       // the main window acts on it, at the beginning of the next match
    Say(on ? L"已打开：以后每场比赛开始时，两队的雷达颜色回到预设。" : L"已关闭：雷达颜色保持你选的。");
}

void SetVibration(bool on)
{
    const bool game = InGame();
    std::wstring err;
    if (!w.store.SetVibration(on, err)) {
        Log(L"系统设置: 手柄振动 = %s —— 没有改成：%s", on ? L"开" : L"关", err.c_str());
        Say(L"没有改成：" + err + L"。", true);
        return;
    }
    Log(L"系统设置: 手柄振动 = %s（%s）", on ? L"开" : L"关", game ? L"运行中的游戏" : (L"存档 " + w.store.Path()).c_str());
    Say(std::wstring(game ? L"已改：" : L"已保存：") + L"手柄振动 = " + (on ? L"开。" : L"关。"));
}

// Opens the list of languages below the box that shows the language.
void PickLanguage()
{
    const HWND hwnd = w.hwnd;
    const uint32_t now = w.store.Word(sysdata::kCommentary);
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < 16; i++) {
        const sysdata::Language& language = sysdata::kLanguages[i];
        if (!w.installed[i] && language.id != now) continue;
        AppendMenuW(menu, MF_STRING | (language.id == now ? MF_CHECKED : 0), i + 1, language.name);
    }
    POINT at = { MulDiv((int)w.languageBox.x, w.dpi, 96), MulDiv((int)(w.languageBox.y + w.languageBox.h + 2), w.dpi, 96) };
    ClientToScreen(hwnd, &at);
    const int picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    // The window may have been closed while the list was open.
    if (w.hwnd != hwnd || picked < 1 || picked > 16) return;
    const sysdata::Language& language = sysdata::kLanguages[picked - 1];
    if (language.id == w.store.Word(sysdata::kCommentary)) return;
    const uint32_t id = language.id;
    Change(std::wstring(L"解说语言 = ") + language.name, sysdata::kCommentary, &id, sizeof id, InGame() ? L"重启游戏后生效。" : L"");
}

void Activate(int id)
{
    static const wchar_t* const kRadar[3] = { L"下", L"半透明", L"关" };
    if (id >= S_TAB && id < S_TAB + PageCount) {
        w.page = id - S_TAB;
        if (!w.warn) w.note.clear();
        return;
    }
    if (id == S_CLOSE) {
        DestroyWindow(w.hwnd);
        return;
    }
    if (w.store.Where() == SystemStore::None) return;
    if (id >= S_RADAR && id < S_RADAR + 3) {
        ChangeByte(std::wstring(L"雷达显示 = ") + kRadar[id - S_RADAR], sysdata::kRadar, id - S_RADAR);
    } else if (id >= S_SPEED && id < S_SPEED + sysdata::kSpeeds) {
        ChangeByte(Fmt(L"比赛速度 = %+d", id - S_SPEED - 2), sysdata::kSpeed, id - S_SPEED, InGame() ? L"下一场比赛起生效。" : L"");
    } else if (id >= S_SHOWN && id < S_SHOWN + 6) {
        const bool shown = w.store.Byte(kShown[id - S_SHOWN].at) == 0;
        ChangeByte(std::wstring(kShown[id - S_SHOWN].name) + (shown ? L" = 关" : L" = 开"), kShown[id - S_SHOWN].at, shown ? 1 : 0);
    } else if (id >= S_HOME && id < S_AWAY + sysdata::kRadarColours) {
        const int team = id >= S_AWAY ? 1 : 0, colour = id - (team ? S_AWAY : S_HOME);
        if (colour >= sysdata::kRadarColours) return;
        ChangeByte(Fmt(L"雷达颜色（%s）= %s", team ? L"客队" : L"主队", kColourNames[colour]), sysdata::kRadarColour + team, colour,
            colour && ResetOn() ? L"下一场比赛开始时会回到预设。" : L"");
    } else if (id == S_RESET) {
        SetRadarReset(!ResetOn());
    } else if (id == S_VIBRATION) {
        SetVibration(!(w.store.Word(sysdata::kFlags) & 1));
    } else if (id == S_LANGUAGE) {
        PickLanguage();
    } else if (id == S_PLACE) {
        PickPlace();
    } else if (id == S_CAMERA) {
        PickCamera();
    }
}

// ---------------------------------------------------------------- drawing

void DrawCard(Canvas& c, float y, float h)
{
    c.Fill(kCardX, y, kCardW, h, 10, c.t.card);
    c.Stroke(kCardX, y, kCardW, h, 10, c.t.line);
}

void DrawLine(Canvas& c, float y)
{
    c.Fill(kCardX + 1, y, kCardW - 2, 96.0f / w.dpi, 0, c.t.line);      // one pixel
}

// One choice of several, ending at `right`. chosen: 0-based.
void DrawChoice(Canvas& c, float right, float y, int idBase, const wchar_t* const* names, int count, float each, int chosen)
{
    const Theme& t = c.t;
    const Rc box = { right - (count * (each + 2) + 2), y, count * (each + 2) + 2, 30 };
    c.Fill(box.x, box.y, box.w, box.h, 8, t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
    for (int i = 0; i < count; i++) {
        const Rc r = { box.x + 2 + i * (each + 2), box.y + 2, each, box.h - 4 };
        const int id = idBase + i;
        const bool on = chosen == i, hot = w.hover == id, down = hot && w.pressed == id;
        if (on) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.primaryDown : t.primary);
        else if (hot) c.Fill(r.x, r.y, r.w, r.h, 6, down ? t.btnDown : t.btnHover);
        c.Text(names[i], r.x, r.y, r.w, r.h, on ? t.onPrimary : t.text, Canvas::Center, on);
        w.hits.push_back({ r, id });
    }
}

// A switch in a row, ending at `right`.
void DrawSwitch(Canvas& c, float right, float rowY, int id, bool on)
{
    const Rc r = { right - 36, rowY + 12, 36, 20 };
    c.Toggle(r.x, r.y, on);
    w.hits.push_back({ { r.x - 8, r.y - 8, r.w + 16, r.h + 16 }, id });
}

// The left half of a row: what the row is about and, under it, a remark in small print. Returns the row's top.
float DrawRow(Canvas& c, float top, int row, const std::wstring& label, const std::wstring& remark = L"")
{
    const float y = top + row * kRow;
    if (row > 0) DrawLine(c, y);
    if (remark.empty()) {
        c.Text(label, kLeft, y, 200, kRow, c.t.text);
    } else {
        c.Text(label, kLeft, y + 5, 200, 19, c.t.text);
        c.Text(remark, kLeft, y + 23, 230, 16, c.t.mute, Canvas::Left, false, 8);
    }
    return y;
}

// The colour of a team on the radar, at the right end of a row: "as the kits", then the nine colours of the game.
void DrawColours(Canvas& c, float rowY, int idBase, int chosen)
{
    const Theme& t = c.t;
    const float cy = rowY + kRow / 2, pitch = 24;
    const Rc pill = { kRight - 9 * pitch - 6 - 46, cy - 12, 46, 24 };
    {
        const bool on = chosen == 0, hot = w.hover == idBase, down = hot && w.pressed == idBase;
        if (on) {
            c.Fill(pill.x, pill.y, pill.w, pill.h, 12, down ? t.primaryDown : t.primary);
        } else {
            c.Fill(pill.x, pill.y, pill.w, pill.h, 12, down ? t.btnDown : hot ? t.btnHover : t.btn);
            c.Stroke(pill.x, pill.y, pill.w, pill.h, 12, t.line);
        }
        c.Text(kColourNames[0], pill.x, pill.y, pill.w, pill.h, on ? t.onPrimary : t.text, Canvas::Center, on, 8.5f);
        w.hits.push_back({ pill, idBase });
    }
    for (int i = 1; i < sysdata::kRadarColours; i++) {
        const float cx = kRight - 9 - (sysdata::kRadarColours - 1 - i) * pitch;
        const int id = idBase + i;
        const unsigned rgb = kColourRgb[i];
        if (chosen == i) {
            // a ring around the one that is chosen
            c.Dot(cx, cy, 11.5f, t.primary);
            c.Dot(cx, cy, 9.5f, t.card);
        } else if (w.hover == id) {
            c.Dot(cx, cy, 11.5f, t.trackOff);
            c.Dot(cx, cy, 9.5f, t.card);
        }
        c.Dot(cx, cy, 7.5f, Gdiplus::Color(255, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb));
        c.Dot(cx, cy, 7.5f, t.trackOff, true);  // white on a white card, black on a dark one: every colour gets an edge
        w.hits.push_back({ { cx - pitch / 2, cy - 12, pitch, 24 }, id });
    }
}

void DrawScreen(Canvas& c)
{
    static const wchar_t* const kRadar[3] = { L"下", L"半透明", L"关" };
    const SystemStore& s = w.store;
    DrawCard(c, kPageTop, 4 * kRow);
    float y = DrawRow(c, kPageTop, 0, L"雷达显示");
    DrawChoice(c, kRight, y + 7, S_RADAR, kRadar, 3, 58, s.Byte(sysdata::kRadar));
    y = DrawRow(c, kPageTop, 1, L"雷达颜色 · 主队");
    DrawColours(c, y, S_HOME, s.Byte(sysdata::kRadarColour));
    y = DrawRow(c, kPageTop, 2, L"雷达颜色 · 客队");
    DrawColours(c, y, S_AWAY, s.Byte(sysdata::kRadarColour + 1));
    // The main window does that, by writing into the running game when it sees a match begin.
    y = DrawRow(c, kPageTop, 3, L"每场比赛开始时恢复成预设", L"两队的颜色都回到预设；工具要开着");
    DrawSwitch(c, kRight, y, S_RESET, ResetOn());

    const float top = kPageTop + 4 * kRow + 10, middle = kW / 2;
    DrawCard(c, top, 3 * kRow);
    for (int i = 0; i < 6; i++) {
        const bool second = i % 2 != 0;
        const float rowY = top + (i / 2) * kRow;
        if (!second && i > 0) DrawLine(c, rowY);
        c.Text(kShown[i].name, second ? middle + 12 : kLeft, rowY, 130, kRow, c.t.text);
        DrawSwitch(c, second ? kRight : middle - 16, rowY, S_SHOWN + i, s.Byte(kShown[i].at) == 0);
    }
}

void DrawSound(Canvas& c)
{
    const Theme& t = c.t;
    const SystemStore& s = w.store;
    DrawCard(c, kPageTop, sysdata::kVolumes * kSlider);
    for (int i = 0; i < sysdata::kVolumes; i++) {
        const float y = kPageTop + i * kSlider, cy = y + kSlider / 2;
        const int id = S_VOLUME + i;
        const bool held = w.drag == id;
        const int value = held ? w.dragValue : s.Byte(sysdata::kVolume + i);
        if (i > 0) DrawLine(c, y);
        c.Text(kVolumeNames[i], kLeft, y, 130, kSlider, t.text);
        const float knob = kTrack.x + kTrack.w * value / sysdata::kVolumeMax;
        c.Fill(kTrack.x, cy - 2, kTrack.w, 4, 2, t.trackOff);
        if (value > 0) c.Fill(kTrack.x, cy - 2, knob - kTrack.x, 4, 2, t.primary);
        const bool hot = held || (w.drag < 0 && w.hover == id);
        c.Dot(knob, cy, hot ? 8.5f : 7.5f, t.primary);
        c.Dot(knob, cy, hot ? 5.0f : 4.5f, t.card);
        c.Text(Fmt(L"%d", value), kRight - 40, y, 40, kSlider, held ? t.sub : t.text, Canvas::Right);
        w.hits.push_back({ { kTrack.x - 12, y + 2, kTrack.w + 24, kSlider - 4 }, id });
    }

    // The language of the commentary: only those the game has, and that takes knowing where the game is.
    const float top = kPageTop + sysdata::kVolumes * kSlider + 10;
    const uint32_t spoken = s.Word(sysdata::kCommentary);
    const sysdata::Language* language = sysdata::FindLanguage(spoken);
    int others = 0;
    for (int i = 0; i < 16; i++)
        if (w.installed[i] && sysdata::kLanguages[i].id != spoken) others++;
    DrawCard(c, top, kRow);
    const std::wstring remark = w.folder.empty() ? L"游戏运行过一次之后才能在这里改" : others == 0 ? L"游戏里没有装别的解说" : InGame() ? L"重启游戏后生效" : L"";
    if (remark.empty()) {
        c.Text(L"解说语言", kLeft, top, 200, kRow, t.text);
    } else {
        c.Text(L"解说语言", kLeft, top + 5, 200, 19, t.text);
        c.Text(remark, kLeft, top + 23, 230, 16, t.mute, Canvas::Left, false, 8);
    }
    const Rc box = { kRight - 180, top + 7, 180, 30 };
    const bool can = others > 0, hot = can && w.hover == S_LANGUAGE, down = hot && w.pressed == S_LANGUAGE;
    c.Fill(box.x, box.y, box.w, box.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
    c.Text(language ? std::wstring(language->name) : Fmt(L"语言 %u", spoken), box.x + 10, box.y, box.w - 36, box.h, can ? t.text : t.sub);
    if (can) {
        c.Chevron(box.x + box.w - 17, box.y + box.h / 2, false, t.glyph);
        w.hits.push_back({ box, S_LANGUAGE });
    }
    w.languageBox = box;
}

void DrawMatch(Canvas& c)
{
    static const wchar_t* const kSpeed[sysdata::kSpeeds] = { L"−2", L"−1", L"0", L"+1", L"+2" };
    const SystemStore& s = w.store;
    DrawCard(c, kPageTop, 2 * kRow);
    float y = DrawRow(c, kPageTop, 0, L"比赛速度", L"下一场比赛起生效，联机比赛不受影响");
    DrawChoice(c, kRight, y + 7, S_SPEED, kSpeed, sysdata::kSpeeds, 34, s.Byte(sysdata::kSpeed));
    y = DrawRow(c, kPageTop, 1, L"手柄振动", InGame() ? L"游戏自己的总开关，立刻生效" : L"游戏自己的总开关");
    DrawSwitch(c, kRight, y, S_VIBRATION, (s.Word(sysdata::kFlags) & 1) != 0);

    // The cameras: the game keeps one for each of seven kinds of match. One is shown at a time.
    const Theme& t = c.t;
    const float top = kPageTop + 2 * kRow + 38;
    const uint8_t* set = s.Camera(w.place);
    c.Text(L"镜头", 14, top - 30, 100, 28, t.text, Canvas::Left, true);
    c.Text(w.placeInUse >= 0 ? std::wstring(L"游戏现在用的是：") + sysdata::kCameraPlaces[w.placeInUse] : L"每种比赛各有一套", 114, top - 30, kW - 128, 28,
        t.mute, Canvas::Right, false, 8.5f);
    DrawCard(c, top, 2 * kRow + sysdata::kCameraSliders * kSlider);
    if (!set || set[sysdata::kCamType] >= sysdata::kCameraTypes) return;
    const sysdata::CameraKind& kind = sysdata::kCameraKinds[set[sysdata::kCamType]];

    // A box that shows what is chosen; a click opens the list.
    const auto drop = [&](const Rc& box, int id, const wchar_t* text) {
        const bool hot = w.hover == id, down = hot && w.pressed == id;
        c.Fill(box.x, box.y, box.w, box.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
        c.Stroke(box.x, box.y, box.w, box.h, 8, t.line);
        c.Text(text, box.x + 10, box.y, box.w - 36, box.h, t.text);
        c.Chevron(box.x + box.w - 17, box.y + box.h / 2, false, t.glyph);
        w.hits.push_back({ box, id });
    };
    y = DrawRow(c, top, 0, L"用于");
    w.placeBox = { kRight - 230, y + 7, 230, 30 };
    drop(w.placeBox, S_PLACE, sysdata::kCameraPlaces[w.place]);
    // What moving a slider does to a camera whose values are not its own.
    const std::wstring remark = kind.sliders == 0 ? L"这种镜头没有可以调的" :
        kind.own < 0 ? std::wstring(L"调滑块会换成「") + sysdata::kCameraKinds[kind.made].name + L"」" : L"";
    y = DrawRow(c, top, 1, L"类型", remark);
    w.cameraBox = { kRight - 180, y + 7, 180, 30 };
    drop(w.cameraBox, S_CAMERA, kind.name);

    for (int i = 0; i < sysdata::kCameraSliders; i++) {
        const float rowY = top + 2 * kRow + i * kSlider, cy = rowY + kSlider / 2;
        const int id = S_CAMSLIDER + i;
        const bool held = w.drag == id;
        const int value = held ? w.dragValue : sysdata::CameraValue(set, i);
        DrawLine(c, rowY);
        c.Text(kSliderNames[i], kLeft, rowY, 130, kSlider, value < 0 ? t.mute : t.text);
        c.Fill(kTrack.x, cy - 2, kTrack.w, 4, 2, t.trackOff);
        if (value < 0) {        // this camera has no such value
            c.Text(L"—", kRight - 40, rowY, 40, kSlider, t.mute, Canvas::Right);
            continue;
        }
        const float knob = kTrack.x + kTrack.w * value / sysdata::kCameraMax;
        if (value > 0) c.Fill(kTrack.x, cy - 2, knob - kTrack.x, 4, 2, t.primary);
        const bool hot = held || (w.drag < 0 && w.hover == id);
        c.Dot(knob, cy, hot ? 8.5f : 7.5f, t.primary);
        c.Dot(knob, cy, hot ? 5.0f : 4.5f, t.card);
        c.Text(Fmt(L"%d", value), kRight - 40, rowY, 40, kSlider, held ? t.sub : t.text, Canvas::Right);
        w.hits.push_back({ { kTrack.x - 12, rowY + 2, kTrack.w + 24, kSlider - 4 }, id });
    }
}

void Paint(HDC dc)
{
    Canvas c(dc, w.dpi, ThemeFor(w.host.dark), w.host.fontFamily);
    const Theme& t = c.t;
    const SystemStore::Source where = w.store.Where();
    w.hits.clear();
    c.Fill(0, 0, kW, kH, 0, t.win);

    static const struct { const wchar_t* name; float width; } kTabs[PageCount] = { { L"比赛画面", 76 }, { L"声音", 56 }, { L"比赛和镜头", 92 } };
    float x = 12;
    for (int i = 0; i < PageCount; i++) {
        const Rc r = { x, 10, kTabs[i].width, 30 };
        const int id = S_TAB + i;
        const bool on = w.page == i;
        if (on) c.Fill(r.x, r.y, r.w, r.h, 8, t.sel);
        else if (w.hover == id) c.Fill(r.x, r.y, r.w, r.h, 8, t.hover);
        c.Text(kTabs[i].name, r.x, r.y, r.w, r.h, on ? t.text : t.sub, Canvas::Center, on);
        w.hits.push_back({ r, id });
        x += r.w + 4;
    }
    // where the settings are right now
    const wchar_t* source = where == SystemStore::Game ? L"运行中的游戏" : where == SystemStore::File ? L"存档文件" : L"现在读不到";
    c.Dot(kW - 14 - c.TextWidth(source, false, 8.5f) - 14, 25, 4, where == SystemStore::Game ? t.live : where == SystemStore::File ? t.mute : t.warn);
    c.Text(source, x + 20, 10, kW - 14 - (x + 20), 30, t.sub, Canvas::Right, false, 8.5f);

    std::wstring hint;
    bool hintWarn = false;
    if (where == SystemStore::None) {
        DrawCard(c, kPageTop, 2 * kRow);
        c.Text(w.store.Problem(), kLeft, kPageTop + 14, kRight - kLeft, 2 * kRow - 28, t.sub, Canvas::Left, false, 9, true);
    } else {
        switch (w.page) {
        case PageScreen: DrawScreen(c); break;
        case PageSound: DrawSound(c); break;
        case PageMatch: DrawMatch(c); break;
        }
        if (where == SystemStore::File) {
            // Which save, when it is not plain: by the end of the account's number.
            const std::wstring account = w.store.Account();
            hint = L"游戏没在运行：改动直接写进存档" + (account.size() > 4 ? L"（账号 …" + account.substr(account.size() - 4) + L"）" : std::wstring()) +
                   L"，下次启动游戏时生效。";
        } else if (w.page == PageScreen) {
            hint = L"这一页的改动立刻显示在比赛画面上，比赛中也可以改。";
        } else if (w.page == PageSound) {
            hint = L"音量先写进游戏：要在游戏的「音量设定」里确认一次，或重启游戏后才听得出来。";
            hintWarn = w.soundChanged;
        } else {
            hint = w.cameraHeld ? L"这次镜头改动没能直接送进正在踢的比赛：进一次暂停菜单再退出来，就换过去了。" :
                                  L"比赛速度从下一场比赛起生效。镜头在比赛中改，画面马上跟着换；万一没有换，进一次暂停菜单再退出来。";
            hintWarn = w.cameraHeld;
        }
    }

    c.Text(w.note, 14, kH - 70, kW - 28, 20, w.warn ? t.warn : t.sub);
    c.Text(hint, 14, kH - 44, kW - 14 - 12 - 84 - 12, 32, hintWarn ? t.warn : t.mute, Canvas::Left, false, 8.5f, true);
    const Rc close = { kW - 12 - 84, kH - 44, 84, 32 };
    const bool hot = w.hover == S_CLOSE, down = hot && w.pressed == S_CLOSE;
    c.Fill(close.x, close.y, close.w, close.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(close.x, close.y, close.w, close.h, 8, t.line);
    c.Text(L"关闭", close.x, close.y, close.w, close.h, t.text, Canvas::Center);
    w.hits.push_back({ close, S_CLOSE });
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
    return S_NONE;
}

// The sliders: those of the volumes and those of the camera. They share where their track is.
bool IsSlider(int id)
{
    return (id >= S_VOLUME && id < S_VOLUME + sysdata::kVolumes) || (id >= S_CAMSLIDER && id < S_CAMSLIDER + sysdata::kCameraSliders);
}

// What a slider shows when it is held at x.
int SliderAt(int id, float x)
{
    const int most = id >= S_CAMSLIDER ? sysdata::kCameraMax : sysdata::kVolumeMax;
    const int value = (int)((x - kTrack.x) / kTrack.w * most + 0.5f);
    return std::max(0, std::min(most, value));
}

void OnPointer(HWND hwnd, UINT msg, LPARAM lp)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / w.dpi, y = GET_Y_LPARAM(lp) * 96.0f / w.dpi;
    const int before = w.hover, beforePressed = w.pressed, beforeDrag = w.drag, beforeValue = w.dragValue;
    int clicked = S_NONE;
    switch (msg) {
    case WM_MOUSEMOVE:
        if (w.drag >= 0) {
            w.dragValue = SliderAt(w.drag, x);
            // In a running game a slider of the camera is written as it moves, as the game's own menu does it:
            // a match that is going on shows every step.
            if (w.drag >= S_CAMSLIDER && w.dragValue != beforeValue && InGame()) SetCameraValue(w.drag - S_CAMSLIDER, w.dragValue);
            break;
        }
        w.hover = HitTest(x, y);
        if (!w.tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            w.tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        w.hover = S_NONE;
        w.tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        w.hover = w.pressed = HitTest(x, y);
        // A slider follows the pointer from here on, and is written when it is let go - one of the camera in a
        // running game at every step on the way as well.
        if (IsSlider(w.pressed)) {
            w.drag = w.pressed;
            w.dragValue = SliderAt(w.pressed, x);
            if (w.drag >= S_CAMSLIDER && InGame()) SetCameraValue(w.drag - S_CAMSLIDER, w.dragValue);
        }
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
        if (w.drag >= 0) {
            const int slider = w.drag;
            w.drag = -1;
            w.pressed = S_NONE;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (slider >= S_CAMSLIDER) SetCameraValue(slider - S_CAMSLIDER, SliderAt(slider, x));
            else SetVolume(slider - S_VOLUME, SliderAt(slider, x));
            w.hover = HitTest(x, y);
            break;
        }
        w.hover = HitTest(x, y);
        if (w.pressed && w.hover == w.pressed) clicked = w.pressed;
        w.pressed = S_NONE;
        if (GetCapture() == hwnd) ReleaseCapture();
        break;
    }
    if (clicked) Activate(clicked);
    if (!w.hwnd) return;        // that was "close"
    if (clicked || w.hover != before || w.pressed != beforePressed || w.drag != beforeDrag || w.dragValue != beforeValue) {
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
    case WM_TIMER:
        // The game changes these settings too, in its own menus; and it starts and ends. Not while a slider is
        // held: what it shows is not written yet.
        if (wp == T_REFRESH && w.drag < 0) Refresh();
        return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        OnPointer(hwnd, msg, lp);
        return 0;
    case WM_CAPTURECHANGED:
        // The pointer was taken away while a slider was held: it goes back to where it was.
        if (w.drag >= 0) {
            w.drag = -1;
            w.pressed = S_NONE;
            Redraw();
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        Log(L"系统设置窗口: 关闭");
        KillTimer(hwnd, T_REFRESH);
        w.hwnd = nullptr;
        w.hover = w.pressed = S_NONE;
        w.tracking = false;
        w.drag = -1;
        w.hits.clear();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void ShowSystemSettings(const SystemHost& host)
{
    if (w.hwnd) {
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
    w.warn = w.soundChanged = w.cameraHeld = false;
    w.folder.clear();
    for (bool& has : w.installed) has = false;
    w.store.Init(host.live, host.settingsFile);
    w.store.Refresh();
    // The camera that is shown first is the one the game uses right now.
    w.placeInUse = w.store.CameraPlace();
    w.place = w.placeInUse >= 0 ? w.placeInUse : 0;
    FindLanguages();
    Log(L"系统设置窗口: 打开（%s）", w.store.Where() == SystemStore::Game ? L"运行中的游戏" :
        w.store.Where() == SystemStore::File ? (L"存档 " + w.store.Path()).c_str() : w.store.Problem().c_str());

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU, exStyle = WS_EX_DLGMODALFRAME;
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
    HWND hwnd = CreateWindowExW(exStyle, kClass, L"系统设置", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
}

void SystemSettingsTheme(bool dark)
{
    if (w.host.dark == dark) return;
    w.host.dark = dark;
    if (!w.hwnd) return;
    ApplyTitleBar(w.hwnd, ThemeFor(dark));
    Redraw();
}
