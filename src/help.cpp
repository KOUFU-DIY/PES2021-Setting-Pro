// The "shortcuts" window. Drawn by the program itself like the others (draw.h). A row of the list can be chosen:
// the picture under the list then marks the buttons that row takes. The picture also lights what is held on a pad
// - on the first one that has something held, until everything on it is let go.
#include "help.h"
#include "draw.h"
#include "log.h"
#include "options.h"
#include "padpic.h"
#include <windowsx.h>
#include <memory>

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.Help";

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi: the same frame as the windows of options.cpp
const float kW = 480, kH = 532;
const float kCardX = 12, kCardW = kW - 24;
const float kLeft = 26, kRight = kW - 26;
const int kRows = 4;
const float kPadTop = 40, kPadRow = 44;         // what can be asked for on a pad: four rows with a remark each
const float kPicCard = kPadTop + kRows * kPadRow + 12, kPicCardH = 252;     // the card with the picture
const float kPicW = 256, kPicH = 180;
const float kPicX = (kW - kPicW) / 2, kPicY = kPicCard + 36;
const int kPicTop = 36;                         // the picture's own rows from here on are shown, kPicH of them
const Rc kClose = { kW - 12 - 84, kH - 44, 84, 32 };

// What can be asked for (PadTick in gui.cpp, in the same order), and the face button of each as a slot.
// What the rows are called is the user's own wording.
const struct {
    const wchar_t* does;
    const wchar_t* how;
    const wchar_t* key;
    int slot;
} kAsks[kRows] = {
    { L"本手柄占用控制器 1 并重置所有手柄", L"关闭「1 号留空」，本手柄坐到 1 号", L"Y", 3 },
    { L"让出控制器 1 并重置所有手柄", L"打开「1 号留空」，1 号留给键盘", L"A", 1 },
    { L"切换主队雷达颜色", L"在比赛中快速切换主队雷达颜色", L"X", 0 },
    { L"切换客队雷达颜色", L"在比赛中快速切换客队雷达颜色", L"B", 2 },
};
const int kSlotLT = 4, kSlotBack = 9;

// Where the buttons are in the picture, in its own 256 x 256 points, and how large: by slot, the first sixteen.
// (Set by eye on the picture.)
struct Spot {
    float x, y, rx, ry;
};
const Spot kSpots[16] = {
    { 179, 128, 10, 10 }, { 198, 143, 10, 10 }, { 217, 126, 10, 10 }, { 199, 112, 10, 10 },     // X A B Y
    { 56, 60, 13, 12 },   { 201, 60, 13, 12 },  { 72, 84, 20, 7 },    { 184, 84, 20, 7 },       // LT RT LB RB
    { 147, 128, 6, 5 },   { 108, 128, 6, 5 },   { 58, 128, 18, 18 },  { 158, 163, 18, 18 },     // start back L3 R3
    { 94, 153, 6, 6 },    { 94, 178, 6, 6 },    { 81, 165, 6, 6 },    { 107, 165, 6, 6 },       // the cross: up down left right
};

Gdiplus::Color Rgb(uint32_t rgb, int alpha = 255)
{
    return Gdiplus::Color((BYTE)alpha, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb);
}
const uint32_t kRing = 0x19C2E6;                                            // what the chosen row takes
const uint32_t kLit = 0x35D8F0;                                             // what is held ...
const uint32_t kFace[4] = { 0x2F9BFF, 0x3CD66B, 0xFF4B4B, 0xF2D02C };       // ... X A B Y in their own colours

struct Help {
    HWND hwnd = nullptr;
    int dpi = 96;
    bool dark = false;
    std::wstring fontFamily;
    bool holdRefresh = true;
    bool hot = false, down = false;     // the pointer is over "close"; it was pressed there
    bool tracking = false;
    int chosen = 0;                     // the row whose buttons the picture marks
    int hotRow = -1;                    // the row under the pointer
    std::wstring owner, ownerName;      // the pad the picture shows (its path; what it is called), empty: none
    uint32_t held = 0;                  // ... and what is held on it
    std::unique_ptr<Gdiplus::Bitmap> picture;       // the pad (padpic.h), while the window is open
};
Help s;     // there is one such window at most

void Redraw()
{
    if (s.hwnd) InvalidateRect(s.hwnd, nullptr, FALSE);
}

// The picture of a pad, from the PNG file the program carries (padpic.h): its background is transparent.
std::unique_ptr<Gdiplus::Bitmap> PadPicture()
{
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, kPadPictureSize);
    if (!memory) return nullptr;
    if (void* to = GlobalLock(memory)) {
        memcpy(to, kPadPicture, kPadPictureSize);
        GlobalUnlock(memory);
    }
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream)) || !stream) {
        GlobalFree(memory);
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> out;
    {
        // (A picture read from a stream goes on reading from it: a copy that stands by itself is kept.)
        Gdiplus::Bitmap file(stream);
        if (file.GetLastStatus() == Gdiplus::Ok && file.GetWidth() && file.GetHeight())
            out.reset(file.Clone(0, 0, (INT)file.GetWidth(), (INT)file.GetHeight(), PixelFormat32bppPARGB));
    }
    stream->Release();
    if (out && out->GetLastStatus() != Gdiplus::Ok) out.reset();
    return out;
}

void Card(Canvas& c, float y, float h)
{
    c.Fill(kCardX, y, kCardW, h, 10, c.t.card);
    c.Stroke(kCardX, y, kCardW, h, 10, c.t.line);
}

// The left half of a row: what is done and, under it, a remark in small print. dim: it cannot be done right now.
void Row(Canvas& c, float y, bool first, const wchar_t* label, const wchar_t* remark, bool dim)
{
    if (!first) c.Fill(kCardX + 1, y, kCardW - 2, 96.0f / s.dpi, 0, c.t.line);    // one pixel
    c.Text(label, kLeft, y + 5, 290, 19, dim ? c.t.mute : c.t.text);
    c.Text(remark, kLeft, y + 23, 290, 16, c.t.mute, Canvas::Left, false, 8);
}

// The keys of a shortcut, ending at kRight: every name is a key cap, "+" is written between them as it is.
// The caps are grey on purpose: green stays what it is everywhere else, "held right now".
void Keys(Canvas& c, float y, const wchar_t* const* parts, int count, bool dim)
{
    const Theme& t = c.t;
    float widths[8] = {}, total = -4;
    count = std::min(count, 8);
    for (int i = 0; i < count; i++) {
        widths[i] = wcscmp(parts[i], L"+") == 0 ? 8.0f : std::max(26.0f, c.TextWidth(parts[i], true, 8.5f) + 14);
        total += widths[i] + 4;
    }
    float x = kRight - total;
    for (int i = 0; i < count; i++) {
        if (wcscmp(parts[i], L"+") == 0) {
            c.Text(L"+", x - 4, y, widths[i] + 8, 22, t.mute, Canvas::Center, false, 8.5f);
        } else {
            c.Fill(x, y, widths[i], 22, 5, t.badge);
            c.Stroke(x, y, widths[i], 22, 5, t.line);
            c.Text(parts[i], x, y, widths[i], 22, dim ? t.mute : t.text, Canvas::Center, true, 8.5f);
        }
        x += widths[i] + 4;
    }
}

// A row that is chosen, or under the pointer: its ground. The card has round corners, which the first and the
// last row follow.
void RowGround(Canvas& c, int row, Gdiplus::Color colour)
{
    const float px = 96.0f / s.dpi, x = kCardX + px, w = kCardW - 2 * px, y = kPadTop + row * kPadRow;
    if (row == 0) {
        c.Fill(x, y + px, w, kPadRow - px, 9, colour);
        c.Fill(x, y + kPadRow / 2, w, kPadRow / 2, 0, colour);
    } else if (row == kRows - 1) {
        c.Fill(x, y, w, kPadRow - px, 9, colour);
        c.Fill(x, y, w, kPadRow / 2, 0, colour);
    } else {
        c.Fill(x, y, w, kPadRow, 0, colour);
    }
}

// From the picture's own points to the window's.
float PicX(float x) { return kPicX + x; }
float PicY(float y) { return kPicY + y - kPicTop; }

// Where a slot is in the picture. The directions of the two sticks are a little off the stick's middle.
Spot SpotOf(int slot)
{
    if (slot < 16) return kSpots[slot];
    const Spot& stick = kSpots[slot < 20 ? 10 : 11];
    const int way = (slot - 16) % 4;        // up, down, left, right
    return { stick.x + (way == 2 ? -11.0f : way == 3 ? 11.0f : 0.0f), stick.y + (way == 0 ? -11.0f : way == 1 ? 11.0f : 0.0f), 6, 6 };
}

// A button that is held lights up.
void Light(Canvas& c, int slot)
{
    const Spot p = SpotOf(slot);
    const uint32_t colour = slot < 4 ? kFace[slot] : kLit;
    c.Oval(PicX(p.x), PicY(p.y), p.rx + 4, p.ry + 4, Rgb(colour, 60));
    c.Oval(PicX(p.x), PicY(p.y), p.rx + 1, p.ry + 1, Rgb(colour, 185));
}

// A button the chosen row takes: a ring around it, and next to the picture what to do with it, with a line to
// the ring. side: -1 the label is left of the picture, 0 at its top, 1 right of it.
void Mark(Canvas& c, int slot, const std::wstring& label, int side)
{
    const Theme& t = c.t;
    const Spot p = SpotOf(slot);
    const float x = PicX(p.x), y = PicY(p.y), r = std::max(p.rx, p.ry) + 4;
    const float w = c.TextWidth(label, true, 8.5f) + 16, h = 20;
    const Gdiplus::Color line(150, t.sub.GetR(), t.sub.GetG(), t.sub.GetB());
    float lx = 0, ly = 0;
    if (side < 0) {
        lx = kPicX - 8 - w, ly = kPicY + 10;
        c.Line(lx + w, ly + h / 2, x - r, y, 1.2f, line);
    } else if (side > 0) {
        lx = kPicX + kPicW + 8, ly = std::max(kPicY + 8, y - 42);
        c.Line(lx, ly + h / 2, x + r, y - 2, 1.2f, line);
    } else {
        lx = kPicX + kPicW / 2 - w / 2, ly = kPicY + 2;
        c.Line(lx + w / 2, ly + h, x, y - r, 1.2f, line);
    }
    c.Ring(x, y, r, 3.2f, Rgb(0xFFFFFF, 235));
    c.Ring(x, y, r, 2.0f, Rgb(kRing));
    c.Fill(lx, ly, w, h, 6, t.card);
    c.Stroke(lx, ly, w, h, 6, line);
    c.Text(label, lx, ly, w, h, t.text, Canvas::Center, true, 8.5f);
}

// What the line under the picture says: where the pad that is shown stands with the chosen row.
std::wstring Say()
{
    const auto& ask = kAsks[s.chosen];
    if (s.owner.empty()) return L"点上面的一行，看它要按哪三个键";
    const uint32_t need = 1u << kSlotLT | 1u << kSlotBack | 1u << ask.slot;
    if (s.held & ~need) return L"多按了别的键，组合不成立";
    if ((s.held & need) == need) return std::wstring(L"组合完成：") + ask.does + L"（这里只演示）";
    if ((s.held >> kSlotLT & 1) && (s.held >> kSlotBack & 1)) return std::wstring(L"LT 和选择已经按住，再按一下 ") + ask.key;
    return L"先按住 LT 和选择";
}

void PaintPicture(Canvas& c)
{
    const Theme& t = c.t;
    Card(c, kPicCard, kPicCardH);
    c.Text(L"手柄示意图", kLeft, kPicCard + 8, 70, 22, t.sub);
    // what the two kinds of mark mean
    c.Ring(kLeft + 82, kPicCard + 19, 4.5f, 1.8f, Rgb(kRing));
    c.Text(L"要按的键", kLeft + 91, kPicCard + 8, 60, 22, t.mute, Canvas::Left, false, 8.5f);
    c.Oval(kLeft + 150, kPicCard + 19, 5, 5, Rgb(kLit, 230));
    c.Text(L"正按着的键", kLeft + 159, kPicCard + 8, 70, 22, t.mute, Canvas::Left, false, 8.5f);
    // whose buttons the picture shows
    if (!s.owner.empty()) {
        // (As wide as the name, with room for what the text is given at its two ends; the heading and the two
        // marks left of it are not run over.)
        const float w = std::min(kRight - (kLeft + 232), c.TextWidth(s.ownerName, false, 8.5f) + 40), x = kRight - w;
        c.Fill(x, kPicCard + 9, w, 20, 10, t.liveBg);
        c.Dot(x + 11, kPicCard + 19, 3, t.live);
        c.Text(s.ownerName, x + 18, kPicCard + 9, w - 22, 20, t.liveText, Canvas::Left, false, 8.5f);
    } else {
        c.Text(L"空闲，等手柄按键", kRight - 150, kPicCard + 8, 150, 22, t.mute, Canvas::Right, false, 8.5f);
    }
    // The pad is black: on the dark card it gets a lighter ground to stand on.
    if (t.dark) c.Fill(kPicX - 8, kPicY, kPicW + 16, kPicH, 12, Rgb(0x3A384E));
    c.Picture(s.picture.get(), kPicX, kPicY, kPicW, kPicH, 0, kPicTop, (int)kPicH);
    for (int slot = 0; slot < 24; slot++)
        if (s.held >> slot & 1) Light(c, slot);
    Mark(c, kSlotLT, L"按住 LT", -1);
    Mark(c, kSlotBack, L"按住 选择", 0);
    Mark(c, kAsks[s.chosen].slot, std::wstring(L"再按 ") + kAsks[s.chosen].key, 1);
    c.Text(Say(), kLeft, kPicCard + kPicCardH - 32, kCardW - 28, 24, t.text);
}

void Paint(HDC dc)
{
    Canvas c(dc, s.dpi, ThemeFor(s.dark), s.fontFamily);
    const Theme& t = c.t;
    c.Fill(0, 0, kW, kH, 0, t.win);

    // What a player can ask for on a pad (PadTick in gui.cpp).
    const bool off = !s.holdRefresh;
    c.Text(L"手柄", 14, 10, 60, 28, t.text, Canvas::Left, true);
    c.Text(off ? L"手柄快捷键已经在 config.ini 里关掉（HoldRefresh=0）" : L"先按住 LT 和选择，再按一下这个键；点一行，下面标出位置", 74, 10, kW - 88, 28,
        off ? t.warn : t.mute, Canvas::Right, false, 8.5f);
    Card(c, kPadTop, kRows * kPadRow);
    if (s.hotRow >= 0 && s.hotRow != s.chosen) RowGround(c, s.hotRow, t.hover);
    RowGround(c, s.chosen, t.sel);
    c.Fill(kCardX + 1, kPadTop + s.chosen * kPadRow + 8, 3, kPadRow - 16, 1.5f, t.primary);
    for (int i = 0; i < kRows; i++) {
        const float y = kPadTop + i * kPadRow;
        const wchar_t* const keys[5] = { L"LT", L"+", L"选择", L"+", kAsks[i].key };
        Row(c, y, i == 0, kAsks[i].does, kAsks[i].how, off);
        Keys(c, y + 11, keys, 5, off);
    }
    PaintPicture(c);
    c.Text(L"这个窗口开着时，快捷键只演示、不执行", 14, kClose.y, kClose.x - 24, kClose.h, t.mute, Canvas::Left, false, 8.5f);
    const bool down = s.down && s.hot;
    c.Fill(kClose.x, kClose.y, kClose.w, kClose.h, 8, down ? t.btnDown : s.hot ? t.btnHover : t.btn);
    c.Stroke(kClose.x, kClose.y, kClose.w, kClose.h, 8, t.line);
    c.Text(L"关闭", kClose.x, kClose.y, kClose.w, kClose.h, t.text, Canvas::Center);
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

// The row at a point, -1 none.
int RowAt(float x, float y)
{
    for (int i = 0; i < kRows; i++)
        if (Rc{ kCardX, kPadTop + i * kPadRow, kCardW, kPadRow }.Has(x, y)) return i;
    return -1;
}

void Choose(int row)
{
    if (row < 0 || row >= kRows || row == s.chosen) return;
    s.chosen = row;
    Redraw();
}

void OnPointer(HWND hwnd, UINT msg, LPARAM lp)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / s.dpi, y = GET_Y_LPARAM(lp) * 96.0f / s.dpi;
    const bool hot = s.hot, down = s.down;
    const int hotRow = s.hotRow;
    bool clicked = false;
    switch (msg) {
    case WM_MOUSEMOVE:
        s.hot = kClose.Has(x, y);
        s.hotRow = RowAt(x, y);
        if (!s.tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            s.tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        s.hot = false;
        s.hotRow = -1;
        s.tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        s.hot = s.down = kClose.Has(x, y);
        Choose(RowAt(x, y));
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
        s.hot = kClose.Has(x, y);
        clicked = s.down && s.hot;
        s.down = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        break;
    }
    if (clicked) DestroyWindow(hwnd);
    else if (s.hot != hot || s.down != down || s.hotRow != hotRow) Redraw();
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        s.hwnd = hwnd;
        s.dpi = (int)GetDpiForWindow(hwnd);
        ApplyTitleBar(hwnd, ThemeFor(s.dark));
        return 0;
    case WM_DPICHANGED: {
        s.dpi = HIWORD(wp);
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
        if (wp == VK_UP || wp == VK_DOWN) {
            Choose(s.chosen + (wp == VK_UP ? -1 : 1));
            return 0;
        }
        break;
    case WM_DESTROY:
        Log(L"快捷键窗口: 关闭");
        s.hwnd = nullptr;
        s.hot = s.down = s.tracking = false;
        s.hotRow = -1;
        s.owner.clear();
        s.ownerName.clear();
        s.held = 0;
        s.picture.reset();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void ShowShortcuts(const HelpHost& host)
{
    if (s.hwnd) {
        SetForegroundWindow(s.hwnd);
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
    s.dark = host.dark;
    s.fontFamily = host.fontFamily;
    s.holdRefresh = host.holdRefresh;
    s.picture = PadPicture();

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU, exStyle = WS_EX_DLGMODALFRAME;
    const int dpi = (int)GetDpiForWindow(host.owner);
    RECT rc = { 0, 0, MulDiv((int)kW, dpi, 96), MulDiv((int)kH, dpi, 96) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
    const int width = rc.right - rc.left, height = rc.bottom - rc.top;
    // Beside the main window, where the list of pads stays in view: to its right, else to its left, and over it
    // when the screen has room on neither side.
    RECT owner;
    GetWindowRect(host.owner, &owner);
    const int gap = MulDiv(8, dpi, 96);
    int x = owner.right + gap, y = owner.top;
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof monitor;
    if (GetMonitorInfoW(MonitorFromWindow(host.owner, MONITOR_DEFAULTTONEAREST), &monitor)) {
        const RECT& work = monitor.rcWork;
        if (x + width > work.right) x = owner.left - gap - width;
        if (x < work.left) x = std::max((int)work.left, std::min((int)(owner.left + (owner.right - owner.left - width) / 2), (int)work.right - width));
        y = std::max((int)work.top, std::min(y, (int)work.bottom - height));
    }
    Log(s.picture ? L"快捷键窗口: 打开" : L"快捷键窗口: 打开（手柄的图没有读出来）");
    HWND hwnd = CreateWindowExW(exStyle, kClass, L"快捷键", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
    else s.picture.reset();
}

void ShortcutsTheme(bool dark)
{
    if (!s.hwnd || s.dark == dark) return;
    s.dark = dark;
    ApplyTitleBar(s.hwnd, ThemeFor(dark));
    Redraw();
}

bool ShortcutsOpen()
{
    return s.hwnd != nullptr;
}

void ShortcutsInput(const std::vector<HelpPad>& pads)
{
    if (!s.hwnd) return;
    std::vector<uint32_t> held;
    int now = -1;
    for (size_t i = 0; i < pads.size(); i++) {
        held.push_back(pads[i].held);
        if (!s.owner.empty() && _wcsicmp(pads[i].path.c_str(), s.owner.c_str()) == 0) now = (int)i;
    }
    const int next = PictureOwner(held, now);
    const std::wstring owner = next >= 0 ? pads[next].path : std::wstring(), name = next >= 0 ? pads[next].name : std::wstring();
    const uint32_t bits = next >= 0 ? pads[next].held : 0;
    if (owner == s.owner && name == s.ownerName && bits == s.held) return;
    s.owner = owner;
    s.ownerName = name;
    s.held = bits;
    Redraw();
}
