// The "advanced settings" window. Drawn by the program itself like the others (draw.h), in the frame of the
// system settings window: tabs, cards, a line about what just happened, a line that explains.
#include "padwin.h"
#include "log.h"
#include "sound.h"
#include <commdlg.h>
#include <windowsx.h>

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.Pads";
enum : UINT_PTR { T_REFRESH = 1 };

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi
const float kW = 480, kH = 572;             // as high as the highest of the other windows (the players')
const float kRow = 44;                          // a row of a form
const float kCardX = 12, kCardW = kW - 24;
const float kLeft = 26, kRight = kW - 26;
const float kPageTop = 50;                      // below the tabs

// Things that can be pointed at.
enum {
    P_NONE = 0, P_CLOSE, P_SOUND, P_OWN, P_RADIO, P_MATES, P_RIVALS, P_UNLOCK,
    P_TAB = 10,             // + Page
    P_VIB = 20,             // + Config::Vibration
    P_BAR = 30,             // + Config::Lightbar
    P_LEDS = 40,            // + Config::Leds
    P_BRIGHT = 50,          // + 0 bright, 1 medium, 2 dim
    P_PARTNERS = 60,        // + the number of computer partners: 0, 1, 2
    P_CURSOR = 70,          // + 0 as co-op has it, 1 as in an ordinary match
    P_LIMIT = 80,           // + 0 three a side at most, 1 no limit
    P_QUIET = 100,          // + the pad's place in the list: the switch of its vibration
    P_SHAKE = 200,          // + the same: a short shake
};
enum Page { PageVibration, PagePlayStation, PageUnlock, PageCoop, PageCount };

struct Win {
    PadsHost host;
    HWND hwnd = nullptr;
    int dpi = 96;
    int page = PageVibration;
    std::vector<PadRow> rows;           // the pads, as they were last asked for

    struct Hit {
        Rc r;
        int id;
    };
    std::vector<Hit> hits;              // what the last paint put where
    int hover = P_NONE, pressed = P_NONE;
    bool tracking = false;

    std::wstring note;                  // one line about what just happened
    bool warn = false;                  // ... and it is a complaint
    SoundTaken sound;                   // what a pad has taken of the computer's sound
    Rc soundBox = {};                   // where the button for giving it back is: its lists open below
    unsigned looks = 0;                 // counts the looks at the pads: the sound is looked at every so many
    CoopNote coop;                      // how co-op mode's changes stand in the game, as the main window last said
};
Win w;      // there is one such window at most; w.hwnd says whether it is open

Config& Cfg() { return *w.host.cfg; }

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

// An option was changed: the main window saves it and acts on it.
void Changed(const std::wstring& what)
{
    Log(L"高级设置窗口: %s", what.c_str());
    if (w.host.changed) w.host.changed();
    if (w.host.coop) w.coop = w.host.coop();
    Say(L"已改：" + what + L"。");
}

Gdiplus::Color Rgb(uint32_t rgb)
{
    return Gdiplus::Color(255, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb);
}

bool SameRow(const PadRow& a, const PadRow& b)
{
    return a.path == b.path && a.key == b.key && a.name == b.name && a.vid == b.vid && a.pid == b.pid && a.seat == b.seat && a.link == b.link &&
           a.playStation == b.playStation && a.xbox == b.xbox && a.triggerMotors == b.triggerMotors && a.battery.Same(b.battery) &&
           a.firmware == b.firmware && a.forwarded == b.forwarded && a.radioNote == b.radioNote && a.radioTrouble == b.radioTrouble;
}

// A PS5 pad on Bluetooth: nothing can be sent to it (ds5.h) unless this program reads it for the game
// (forward.h) - which it does while that is switched on and the pad sits on a controller of the running game.
bool OnRadio(const PadRow& p) { return p.playStation && p.link == PadLink::Bluetooth; }
// Whether a pad's vibration is something to set here ...
bool CanVibrate(const PadRow& p) { return p.xbox || (p.playStation && (!OnRadio(p) || Cfg().radio)); }
// ... and whether the pad can be shaken at this moment.
bool CanShakeNow(const PadRow& p) { return p.xbox || (p.playStation && (!OnRadio(p) || p.forwarded)); }

// For a PS5 pad on Bluetooth that takes nothing right now: why.
std::wstring RadioText(const PadRow& p)
{
    if (!p.radioNote.empty()) return p.radioNote;
    return Cfg().radio ? L"等待接管" : L"蓝牙完整功能关着：不震动，读不到电量";
}

// Looks at the pads again, and every two seconds at the computer's sound; the window is drawn anew when
// something changed.
void Refresh()
{
    std::vector<PadRow> rows = w.host.pads ? w.host.pads() : std::vector<PadRow>();
    bool same = rows.size() == w.rows.size();
    for (size_t i = 0; same && i < rows.size(); i++) same = SameRow(rows[i], w.rows[i]);
    if (!same) {
        w.rows.swap(rows);
        Redraw();
    }
    const CoopNote coop = w.host.coop ? w.host.coop() : CoopNote();
    if (coop.text != w.coop.text || coop.trouble != w.coop.trouble) {
        w.coop = coop;
        if (w.page == PageCoop) Redraw();
    }
    if (w.looks++ % 4 != 0) return;
    // Only a PS5 pad on a cable is a sound card: without one there is nothing to ask Windows about.
    bool cable = false;
    for (const PadRow& p : w.rows) cable = cable || (p.playStation && !OnRadio(p));
    SoundTaken now;
    if (cable) ReadSoundTaken(now);
    if (!now.Same(w.sound)) {
        w.sound = now;
        Redraw();
    }
}

// ---------------------------------------------------------------- what a click does

// Lets the user pick a colour, beginning with the one given. False when nothing was picked.
bool PickColour(uint32_t& rgb)
{
    static COLORREF kept[16];
    CHOOSECOLORW cc = {};
    cc.lStructSize = sizeof cc;
    cc.hwndOwner = w.hwnd;
    cc.rgbResult = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    cc.lpCustColors = kept;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    const HWND hwnd = w.hwnd;
    // The window may be closed while the box is open.
    if (!ChooseColorW(&cc) || w.hwnd != hwnd) return false;
    rgb = (uint32_t)GetRValue(cc.rgbResult) << 16 | (uint32_t)GetGValue(cc.rgbResult) << 8 | GetBValue(cc.rgbResult);
    return true;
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

// The computer's sound goes back from the pad to another device: the only other one, or the one that is picked
// from a list. First what is played, then what is recorded.
void GiveSoundBack()
{
    static const wchar_t* const kWhat[2] = { L"播放", L"录音" };
    SoundTaken now;
    if (!ReadSoundTaken(now) || !now.Any()) {
        w.sound = now;
        Say(L"电脑的默认声音设备已经不是手柄了。");
        return;
    }
    std::wstring done, failed;
    for (int f = 0; f < 2; f++) {
        if (!now.taken[f]) continue;
        const std::vector<SoundDevice>& others = now.others[f];
        if (others.empty()) {
            failed += Fmt(L"没有别的%s设备可以换。", kWhat[f]);
            continue;
        }
        size_t pick = 0;
        if (others.size() > 1) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, f == SoundPlay ? L"声音从哪里出来" : L"用哪个麦克风");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            for (size_t i = 0; i < others.size() && i < 30; i++) AppendMenuW(menu, MF_STRING, i + 1, others[i].name.c_str());
            const int picked = PickBelow(w.soundBox, menu);
            if (!w.hwnd) return;
            if (picked < 1) continue;
            pick = (size_t)picked - 1;
        }
        unsigned long error = 0;
        if (SetDefaultSound(others[pick].id, error)) {
            Log(L"声音设备: 默认%s设备从手柄（%s）换成 %s", kWhat[f], now.pad[f].c_str(), others[pick].name.c_str());
            done += Fmt(L"%s换成「%s」。", kWhat[f], others[pick].name.c_str());
        } else {
            Log(L"声音设备: 默认%s设备没有换成 %s（错误 0x%08lX）", kWhat[f], others[pick].name.c_str(), error);
            failed += Fmt(L"%s设备没有换成（错误 0x%08lX）。", kWhat[f], error);
        }
    }
    ReadSoundTaken(w.sound);
    if (!failed.empty()) Say(done + failed, true);
    else if (!done.empty()) Say(L"已改：" + done);
    else Redraw();
}

void Activate(int id)
{
    static const wchar_t* const kModes[3] = { L"不震动", L"原版", L"加强" };
    static const wchar_t* const kBars[Config::BarCount] = { L"跟随光标颜色", L"跟随球衣色", L"跟随雷达颜色", L"自选颜色", L"关" };
    static const wchar_t* const kLeds[Config::LedsCount] = { L"控制器号", L"电量", L"关" };
    static const wchar_t* const kBright[3] = { L"亮", L"中", L"暗" };
    Config& cfg = Cfg();
    if (id >= P_TAB && id < P_TAB + PageCount) {
        w.page = id - P_TAB;
        if (!w.warn) w.note.clear();
    } else if (id == P_CLOSE) {
        DestroyWindow(w.hwnd);
    } else if (id >= P_VIB && id < P_VIB + 3) {
        if ((int)cfg.vibration == id - P_VIB) return;
        cfg.vibration = (Config::Vibration)(id - P_VIB);
        Changed(std::wstring(L"震动 = ") + kModes[id - P_VIB]);
    } else if (id >= P_BAR && id < P_BAR + Config::BarCount) {
        if ((int)cfg.lightbar == id - P_BAR) return;
        cfg.lightbar = (Config::Lightbar)(id - P_BAR);
        Changed(std::wstring(L"灯条 = ") + kBars[id - P_BAR]);
    } else if (id >= P_LEDS && id < P_LEDS + Config::LedsCount) {
        if ((int)cfg.leds == id - P_LEDS) return;
        cfg.leds = (Config::Leds)(id - P_LEDS);
        Changed(std::wstring(L"指示灯 = ") + kLeds[id - P_LEDS]);
    } else if (id >= P_BRIGHT && id < P_BRIGHT + 3) {
        if (cfg.ledBrightness == id - P_BRIGHT) return;
        cfg.ledBrightness = id - P_BRIGHT;
        Changed(std::wstring(L"指示灯亮度 = ") + kBright[id - P_BRIGHT]);
    } else if (id == P_OWN) {
        uint32_t rgb = cfg.lightColour;
        if (!PickColour(rgb) || rgb == cfg.lightColour) return;
        cfg.lightColour = rgb;
        Changed(Fmt(L"灯条的自选颜色 = #%06X", rgb));
    } else if (id == P_SOUND) {
        GiveSoundBack();
    } else if (id == P_RADIO) {
        // Whether a pad is in this program's hands right now: it is switched off when it is given back.
        bool held = false;
        for (const PadRow& p : w.rows) held = held || p.forwarded || !p.radioNote.empty();
        cfg.radio = !cfg.radio;
        Changed(cfg.radio ? L"蓝牙完整功能 = 开" : L"蓝牙完整功能 = 关");
        if (cfg.radio) Say(L"已开：蓝牙连接的 PS 手柄由本工具接管，震动、灯光、电量都可用，不用等游戏。");
        else if (held) Say(L"已关：手柄会关机，按一下 PS 键重新连上。");
    } else if (id == P_MATES) {
        cfg.shareMates = !cfg.shareMates;
        Changed(cfg.shareMates ? L"共享队友震动 = 开" : L"共享队友震动 = 关");
    } else if (id == P_RIVALS) {
        cfg.shareRivals = !cfg.shareRivals;
        Changed(cfg.shareRivals ? L"共享对手震动 = 开" : L"共享对手震动 = 关");
    } else if (id == P_UNLOCK) {
        cfg.unlock = !cfg.unlock;
        Changed(cfg.unlock ? L"权限解锁 = 开" : L"权限解锁 = 关");
    } else if (id >= P_PARTNERS && id < P_PARTNERS + 3) {
        if (cfg.coopPartners == id - P_PARTNERS) return;
        cfg.coopPartners = id - P_PARTNERS;
        Changed(Fmt(L"合作模式的计算机搭档 = %d 个", cfg.coopPartners));
    } else if (id >= P_CURSOR && id < P_CURSOR + 2) {
        if (cfg.coopFriendly == (id == P_CURSOR + 1)) return;
        cfg.coopFriendly = id == P_CURSOR + 1;
        Changed(cfg.coopFriendly ? L"合作模式的光标切换 = 同友谊赛" : L"合作模式的光标切换 = 原版");
    } else if (id >= P_LIMIT && id < P_LIMIT + 2) {
        if (cfg.coopNoLimit == (id == P_LIMIT + 1)) return;
        cfg.coopNoLimit = id == P_LIMIT + 1;
        Changed(cfg.coopNoLimit ? L"合作模式的每方人数 = 不限" : L"合作模式的每方人数 = 最多 3 人");
    } else if (id >= P_QUIET && id < P_QUIET + 100) {
        const size_t i = (size_t)(id - P_QUIET);
        if (i >= w.rows.size() || w.rows[i].key.empty()) return;
        const bool quiet = !cfg.Quiet(w.rows[i].key);
        cfg.SetQuiet(w.rows[i].key, quiet);
        Changed(L"「" + w.rows[i].name + (quiet ? L"」不震动" : L"」震动"));
    } else if (id >= P_SHAKE && id < P_SHAKE + 100) {
        const size_t i = (size_t)(id - P_SHAKE);
        if (i >= w.rows.size()) return;
        Log(L"高级设置窗口: 试一下 %s", w.rows[i].name.c_str());
        if (w.host.shake) w.host.shake(w.rows[i].path);
        Say(L"「" + w.rows[i].name + L"」震了一下。没有感觉到的话，它不是你手里这只。");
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

// A switch, its top left corner at x, y. With `can` false it is shown, but cannot be used.
void DrawSwitch(Canvas& c, float x, float y, int id, bool on, bool can = true)
{
    const Theme& t = c.t;
    c.Toggle(x, y, on);
    if (!can) {
        // Faded: the colour of the card over it, half see-through.
        c.Fill(x - 1, y - 1, 38, 22, 11, Gdiplus::Color(150, t.card.GetR(), t.card.GetG(), t.card.GetB()));
        return;
    }
    w.hits.push_back({ { x - 8, y - 8, 52, 36 }, id });
}

void DrawButton(Canvas& c, const Rc& r, int id, const std::wstring& text, bool enabled = true)
{
    const Theme& t = c.t;
    const bool hot = enabled && w.hover == id, down = hot && w.pressed == id;
    c.Fill(r.x, r.y, r.w, r.h, 8, down ? t.btnDown : hot ? t.btnHover : t.btn);
    c.Stroke(r.x, r.y, r.w, r.h, 8, t.line);
    c.Text(text, r.x + 6, r.y, r.w - 12, r.h, enabled ? t.text : t.mute, Canvas::Center);
    if (enabled) w.hits.push_back({ r, id });
}

// The left half of a row: what the row is about and, under it, a remark in small print. Returns the row's top.
float DrawRow(Canvas& c, float top, int row, const std::wstring& label, const std::wstring& remark = L"", float remarkWidth = 230)
{
    const float y = top + row * kRow;
    if (row > 0) DrawLine(c, y);
    if (remark.empty()) {
        c.Text(label, kLeft, y, 200, kRow, c.t.text);
    } else {
        c.Text(label, kLeft, y + 5, 200, 19, c.t.text);
        c.Text(remark, kLeft, y + 23, remarkWidth, 16, c.t.mute, Canvas::Left, false, 8);
    }
    return y;
}

// The number of the controller a pad sits on, on the colour that controller's cursor has in the game; a dash
// in a frame for a pad without a controller.
void DrawBadge(Canvas& c, float x, float y, float size, int seat)
{
    const Theme& t = c.t;
    if (seat < 1 || seat > 8) {
        c.Stroke(x, y, size, size, 6, t.line);
        c.Text(L"–", x, y, size, size, t.mute, Canvas::Center, false, 8.5f);
        return;
    }
    const uint32_t rgb = kCursorColours[seat - 1];
    const int light = (int)(((rgb >> 16) & 0xFF) * 299 + ((rgb >> 8) & 0xFF) * 587 + (rgb & 0xFF) * 114) / 1000;
    c.Fill(x, y, size, size, 6, Rgb(rgb));
    c.Text(Fmt(L"%d", seat), x, y, size, size, light >= 120 ? Gdiplus::Color(255, 0x14, 0x12, 0x1C) : Gdiplus::Color(255, 255, 255, 255), Canvas::Center,
        true, 8.5f);
}

// A pad's name and, after it, how it is connected. The name is `width` wide at most.
void DrawName(Canvas& c, const PadRow& p, float x, float y, float width, bool bold)
{
    const Theme& t = c.t;
    const wchar_t* link = LinkName(p.link);
    const float tag = *link ? c.TextWidth(link, false, 7.5f) + 11 + 6 : 0;
    // (Text is drawn with some room at both ends, which the measured width does not have.)
    const float name = std::min(c.TextWidth(p.name, bold) + 10, width - tag);
    c.Text(p.name, x, y, name, 20, t.text, Canvas::Left, bold);
    if (*link) DrawPadTag(c, x + name, y + 10, link, p.link == PadLink::Bluetooth ? t.text : t.sub);
}

// Every connected pad in a row, from `top` down: what it is and how it is connected, its battery, a short shake
// that tells it from the others, and the switch of its vibration.
void DrawPads(Canvas& c, float top)
{
    const Theme& t = c.t;
    const Config& cfg = Cfg();
    const size_t count = w.rows.size();
    if (!count) {
        DrawCard(c, top, 2 * kRow);
        c.Text(L"没有连接手柄。", kLeft, top, kRight - kLeft, 2 * kRow, t.sub);
        return;
    }
    // Eight pads have to fit above the lines at the bottom: the more there are, the lower the rows.
    const float room = kH - 76 - top;
    const float rowH = std::max(38.0f, std::min(52.0f, (float)(int)(room / count)));     // (38: two lines of text)
    // From the right: the switch of the pad's vibration, the button that shakes it, its battery.
    const float switchX = kRight - 36, buttonX = switchX - 12 - 62, batteryRight = buttonX - 12;
    DrawCard(c, top, rowH * count);
    for (size_t i = 0; i < count; i++) {
        const PadRow& p = w.rows[i];
        const float y = top + i * rowH, first = y + (rowH - 38) / 2;       // two lines: 20 and 17 high
        if (i > 0) DrawLine(c, y);
        DrawBadge(c, 26, y + (rowH - 26) / 2, 26, p.seat);

        // A PS5 pad on Bluetooth has its switch like any other; it can be shaken once it is read for the game.
        const bool can = CanVibrate(p);
        if (can) {
            DrawButton(c, { buttonX, y + (rowH - 28) / 2, 62, 28 }, P_SHAKE + (int)i, L"试一下", CanShakeNow(p));
            DrawSwitch(c, switchX, y + (rowH - 20) / 2, P_QUIET + (int)i, !cfg.Quiet(p.key));
        } else if (OnRadio(p)) {
            DrawSwitch(c, switchX, y + (rowH - 20) / 2, P_NONE, false, false);
        }
        // The name and the line below it end where the battery begins.
        const float end = DrawPadBattery(c, batteryRight, y + rowH / 2, p.battery) - 6;
        DrawName(c, p, 64, first, end - 64, true);

        // What it is - and what is in the way, when it does not shake.
        std::wstring line = Fmt(L"%04X:%04X", p.vid, p.pid);
        if (OnRadio(p) && !p.forwarded) line += L" · " + RadioText(p);
        else if (OnRadio(p) && !p.radioNote.empty()) line += L" · " + p.radioNote;
        else if (!p.xbox && !p.playStation) line += L" · 不能震动";
        else if (p.firmware) line += Fmt(L" · 固件 %02X.%02X", p.firmware >> 8, p.firmware & 0xFF);
        c.Text(line, 64, first + 21, end - 64, 17, OnRadio(p) && p.radioTrouble ? t.warn : t.mute, Canvas::Left, false, 8);
    }
    if (top + rowH * count + 28 <= kH - 76)
        c.Text(L"号码的底色是这个控制器在游戏里的光标颜色；开关管这只手柄震不震。", 14, top + rowH * count + 8, kW - 28, 20, t.mute, Canvas::Left, false, 8.5f);
}

// The vibration: how hard, and whose vibration a pad gets besides its own - and below that every pad with its
// own switch.
void DrawVibration(Canvas& c)
{
    static const wchar_t* const kModes[3] = { L"不震动", L"原版", L"加强" };
    const Config& cfg = Cfg();
    const float top = kPageTop;
    DrawCard(c, top, 3 * kRow);
    float y = DrawRow(c, top, 0, L"震动", L"加强：Xbox 加扳机，PS 手柄换更脆的震法", 240);
    DrawChoice(c, kRight, y + 7, P_VIB, kModes, 3, 58, (int)cfg.vibration);
    y = DrawRow(c, top, 1, L"共享队友震动", L"比赛中，队友的手柄震，你的也震");
    DrawSwitch(c, kRight - 36, y + 12, P_MATES, cfg.shareMates);
    y = DrawRow(c, top, 2, L"共享对手震动", L"比赛中，对手的手柄震，你的也震");
    DrawSwitch(c, kRight - 36, y + 12, P_RIVALS, cfg.shareRivals);
    DrawPads(c, top + 3 * kRow + 10);
}

// The switch that lets every pad do what the game lets one controller do alone (unlock.h), and below it what
// that comes to, screen by screen.
void DrawUnlock(Canvas& c)
{
    static const struct { const wchar_t* where; const wchar_t* what; } kItems[] = {
        { L"标题画面", L"所有手柄都能按键进入" },
        { L"菜单和暂停菜单", L"所有手柄都能操作" },
        { L"选边界面", L"所有手柄都能确定和返回" },
        { L"选球队、设阵型", L"同一方的手柄都能操作本方的界面" },
        { L"比赛中暂停", L"没选边的手柄也能暂停" },
        { L"攻防等级和战术", L"同一方的其他手柄也能调" },
    };
    const Theme& t = c.t;
    float top = kPageTop;
    DrawCard(c, top, 52);
    c.Text(L"权限解锁", kLeft, top + 7, 250, 20, t.text);
    c.Text(L"游戏只让一个控制器做的事，所有手柄都能做", kLeft, top + 27, 340, 17, t.mute, Canvas::Left, false, 8);
    DrawSwitch(c, kRight - 36, top + 16, P_UNLOCK, Cfg().unlock);

    top += 52 + 10;
    const float rowH = 32;
    const int count = (int)(sizeof kItems / sizeof kItems[0]);
    DrawCard(c, top, rowH * count);
    for (int i = 0; i < count; i++) {
        const float y = top + i * rowH;
        if (i > 0) DrawLine(c, y);
        c.Text(kItems[i].where, kLeft, y, 124, rowH, Cfg().unlock ? t.text : t.mute);
        c.Text(kItems[i].what, kLeft + 128, y, kRight - kLeft - 128, rowH, Cfg().unlock ? t.sub : t.mute, Canvas::Left, false, 8.5f);
    }
}

// Co-op mode: three things the game decides in its code (coop.h).
void DrawCoop(Canvas& c)
{
    static const wchar_t* const kPartners[3] = { L"0", L"1", L"2" };
    static const wchar_t* const kCursor[2] = { L"原版", L"同友谊赛" };
    static const wchar_t* const kLimit[2] = { L"最多 3 人", L"不限" };
    const Theme& t = c.t;
    const Config& cfg = Cfg();
    const float top = kPageTop;
    DrawCard(c, top, 3 * kRow);
    float y = DrawRow(c, top, 0, L"计算机搭档", L"一方只有 1 人时补几个（原版 2）；暂停后继续时生效", 290);
    DrawChoice(c, kRight, y + 7, P_PARTNERS, kPartners, 3, 40, cfg.coopPartners);
    y = DrawRow(c, top, 1, L"光标切换", L"传球后何时换到接球人，原版要等他接近球", 270);
    DrawChoice(c, kRight, y + 7, P_CURSOR, kCursor, 2, 66, cfg.coopFriendly ? 1 : 0);
    y = DrawRow(c, top, 2, L"每方人数", L"选不限：第 4 人起没有名牌，半场统计表会错行", 270);
    DrawChoice(c, kRight, y + 7, P_LIMIT, kLimit, 2, 66, cfg.coopNoLimit ? 1 : 0);

    // How that stands in the game right now.
    const float below = top + 3 * kRow + 10;
    DrawCard(c, below, kRow);
    const bool own = cfg.coopPartners == 2 && !cfg.coopFriendly && !cfg.coopNoLimit;
    c.Dot(31, below + kRow / 2, 3.5f, w.coop.trouble ? t.warn : own ? t.mute : t.live);
    c.Text(w.coop.text.empty() ? std::wstring(L"还没有看过游戏") : w.coop.text, 42, below + 5, kRight - 42, 19, t.text);
    c.Text(own ? L"三项都是原版：不动游戏" : L"只在合作模式的比赛里起作用，别的比赛不变", 42, below + 23, kRight - 42, 16, t.mute, Canvas::Left, false, 8);
}

// What PS5 pads show on top of the vibration.
void DrawPlayStation(Canvas& c)
{
    static const wchar_t* const kBars[Config::BarCount] = { L"光标色", L"球衣色", L"雷达色", L"自选", L"关" };
    static const wchar_t* const kLeds[Config::LedsCount] = { L"控制器号", L"电量", L"关" };
    static const wchar_t* const kBright[3] = { L"亮", L"中", L"暗" };
    const Theme& t = c.t;
    const Config& cfg = Cfg();

    // Bluetooth: a pad that is sent anything there is lost to the game - unless this program reads it from then
    // on and writes its input into the game (forward.h). On unless the user switches it off.
    float top = kPageTop;
    DrawCard(c, top, 52);
    c.Text(L"蓝牙完整功能", kLeft, top + 7, 250, 20, t.text);
    c.Text(L"解锁震动、灯光、电量；关闭或退出时手柄会关机", kLeft, top + 27, 340, 17, t.mute, Canvas::Left, false, 8);
    DrawSwitch(c, kRight - 36, top + 16, P_RADIO, cfg.radio);

    // the lights
    top += 52 + 10;
    DrawCard(c, top, 4 * kRow);
    float y = DrawRow(c, top, 0, L"灯条", L"跟着游戏变");
    DrawChoice(c, kRight, y + 7, P_BAR, kBars, Config::BarCount, 50, (int)cfg.lightbar);
    if (cfg.lightbar == Config::BarCursor) {
        DrawRow(c, top, 1, L"光标色", L"这个控制器在游戏里的光标颜色；看灯就知道自己是几号", 400);
    } else if (cfg.lightbar == Config::BarOwn) {
        y = DrawRow(c, top, 1, L"自选颜色", L"所有 PS 手柄都用这个颜色，点一下换");
        const Rc box = { kRight - 64, y + 9, 64, 26 };
        c.Fill(box.x, box.y, box.w, box.h, 8, Rgb(cfg.lightColour));
        c.Stroke(box.x, box.y, box.w, box.h, 8, w.hover == P_OWN ? t.sub : t.trackOff);
        w.hits.push_back({ box, P_OWN });
    } else if (cfg.lightbar == Config::BarKit) {
        DrawRow(c, top, 1, L"球衣色", L"这只手柄所在球队的球衣主色；知道球衣之前，主队红、客队蓝", 400);
    } else if (cfg.lightbar == Config::BarRadar) {
        DrawRow(c, top, 1, L"雷达色", L"和雷达上这支球队的颜色一样；雷达是预设时，就是球衣色", 400);
    } else {
        DrawRow(c, top, 1, L"灯条不亮");
    }
    y = DrawRow(c, top, 2, L"指示灯", L"触摸板下面的五颗");
    DrawChoice(c, kRight, y + 7, P_LEDS, kLeds, Config::LedsCount, 62, (int)cfg.leds);
    y = DrawRow(c, top, 3, L"亮度", L"指示灯的亮度");
    DrawChoice(c, kRight, y + 7, P_BRIGHT, kBright, 3, 44, cfg.ledBrightness);

    // Only while a pad has taken the computer's sound.
    w.soundBox = {};
    if (!w.sound.Any()) return;
    top += 4 * kRow + 10;
    DrawCard(c, top, kRow);
    c.Dot(31, top + kRow / 2, 3.5f, t.warn);
    c.Text(L"电脑的声音被手柄占用了", 42, top + 5, 230, 19, t.text);
    c.Text(w.sound.taken[SoundPlay] ? L"默认播放设备现在是手柄的扬声器" : L"默认麦克风现在是手柄的", 42, top + 23, 240, 16, t.mute, Canvas::Left, false, 8);
    // With one other device its name is on the button; with several a list opens.
    const std::vector<SoundDevice>& others = w.sound.others[w.sound.taken[SoundPlay] ? SoundPlay : SoundRecord];
    std::wstring text = L"切回…";
    if (others.size() == 1) {
        // "扬声器 (Realtek(R) Audio)" -> "切回 扬声器"
        const size_t paren = others[0].name.find(L" (");
        text = L"切回 " + (paren == std::wstring::npos ? others[0].name : others[0].name.substr(0, paren));
    }
    w.soundBox = { kRight - 132, top + 7, 132, 30 };
    DrawButton(c, w.soundBox, P_SOUND, text, !others.empty());
}

void Paint(HDC dc)
{
    Canvas c(dc, w.dpi, ThemeFor(w.host.dark), w.host.fontFamily);
    const Theme& t = c.t;
    w.hits.clear();
    c.Fill(0, 0, kW, kH, 0, t.win);

    static const struct { const wchar_t* name; float width; } kTabs[PageCount] = { { L"震动", 56 }, { L"PS 手柄", 76 }, { L"权限解锁", 76 },
                                                                                   { L"合作模式", 76 } };
    float x = 12;
    for (int i = 0; i < PageCount; i++) {
        const Rc r = { x, 10, kTabs[i].width, 30 };
        const int id = P_TAB + i;
        const bool on = w.page == i;
        if (on) c.Fill(r.x, r.y, r.w, r.h, 8, t.sel);
        else if (w.hover == id) c.Fill(r.x, r.y, r.w, r.h, 8, t.hover);
        c.Text(kTabs[i].name, r.x, r.y, r.w, r.h, on ? t.text : t.sub, Canvas::Center, on);
        w.hits.push_back({ r, id });
        x += r.w + 4;
    }
    c.Text(w.rows.empty() ? std::wstring(L"没有连接手柄") : Fmt(L"已连接 %d 只", (int)w.rows.size()), x + 20, 10, kW - 14 - (x + 20), 30, t.sub,
        Canvas::Right, false, 8.5f);

    const wchar_t* hint = L"";
    switch (w.page) {
    case PageVibration:
        DrawVibration(c);
        hint = L"「试一下」让这只手柄震一下，认一认哪只是哪只。游戏自己的「手柄振动」也要开着（系统设置 → 比赛和镜头）。";
        break;
    case PagePlayStation:
        DrawPlayStation(c);
        hint = L"灯光在手柄入座之后生效，不用等游戏运行；球衣色、雷达色要进了比赛才有。退出本工具，手柄恢复原样。";
        break;
    case PageUnlock:
        DrawUnlock(c);
        hint = L"改的是运行中游戏的数据，不动游戏文件；关掉开关或退出本工具，游戏恢复原样。只支持 PES2021.exe 1.1.0.0。";
        break;
    case PageCoop:
        DrawCoop(c);
        hint = L"这三项改的是运行中游戏的代码，只支持 PES2021.exe 1.1.0.0；改回原版或退出本工具时还原。";
        break;
    }

    c.Text(w.note, 14, kH - 70, kW - 28, 20, w.warn ? t.warn : t.sub);
    c.Text(hint, 14, kH - 44, kW - 14 - 12 - 84 - 12, 32, t.mute, Canvas::Left, false, 8.5f, true);
    DrawButton(c, { kW - 12 - 84, kH - 44, 84, 32 }, P_CLOSE, L"关闭");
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
        // Pads come and go, take seats, and their batteries run down.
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
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        Log(L"高级设置窗口: 关闭");
        KillTimer(hwnd, T_REFRESH);
        w.hwnd = nullptr;
        w.hover = w.pressed = P_NONE;
        w.tracking = false;
        w.hits.clear();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

float DrawPadBattery(Canvas& c, float right, float cy, const PadBattery& battery)
{
    if (battery.kind == PadBattery::None) return right;
    const Theme& t = c.t;
    static const wchar_t* const kSteps[4] = { L"空", L"低", L"中", L"满" };
    const int step = std::min(std::max(battery.value, 0), 3);
    const std::wstring text = battery.kind == PadBattery::Percent ? Fmt(L"%d%%", battery.value) : kSteps[step];
    const float fill = battery.kind == PadBattery::Percent ? battery.value / 100.0f : step / 3.0f;
    const Gdiplus::Color colour = battery.Low() ? t.warn : t.sub;
    const float width = c.TextWidth(text, false, 8) + 4;
    const float x = right - width - 24;
    c.Cell(x, cy, fill, colour);
    c.Text(text, x + 24, cy - 10, width + 8, 20, colour, Canvas::Left, false, 8);
    if (!battery.charging) return x;
    c.Bolt(x - 7, cy, t.live);
    return x - 12;
}

float DrawPadTag(Canvas& c, float x, float cy, const wchar_t* text, Gdiplus::Color colour)
{
    const float width = c.TextWidth(text, false, 7.5f) + 11;
    c.Stroke(x, cy - 8, width, 16, 5, c.t.line);
    c.Text(text, x, cy - 8, width, 16, colour, Canvas::Center, false, 7.5f);
    return width;
}

void ShowPads(const PadsHost& host)
{
    if (w.hwnd) {
        SetForegroundWindow(w.hwnd);
        return;
    }
    if (!host.owner || !host.cfg) return;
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
    w.sound = SoundTaken();
    w.looks = 0;
    w.rows.clear();
    w.coop = host.coop ? host.coop() : CoopNote();
    Refresh();
    Log(L"高级设置窗口: 打开（%d 只手柄）", (int)w.rows.size());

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
    HWND hwnd = CreateWindowExW(exStyle, kClass, L"高级设置", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
}

void PadsTheme(bool dark)
{
    if (w.host.dark == dark) return;
    w.host.dark = dark;
    if (!w.hwnd) return;
    ApplyTitleBar(w.hwnd, ThemeFor(dark));
    Redraw();
}
