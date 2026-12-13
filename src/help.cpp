// The "shortcuts" window. Drawn by the program itself like the others (draw.h); the only thing in it that can be
// pointed at is "close".
#include "help.h"
#include "draw.h"
#include "log.h"
#include <windowsx.h>

namespace {

const wchar_t kClass[] = L"PES2021SettingsPro.Help";

struct Rc {
    float x, y, w, h;
    bool Has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// layout, at 96 dpi: the same frame as the windows of options.cpp
const float kW = 480, kH = 316;
const float kCardX = 12, kCardW = kW - 24;
const float kLeft = 26, kRight = kW - 26;
const float kPadTop = 40, kPadRow = 44;         // what can be asked for on a pad: five rows with a remark each
const Rc kClose = { kW - 12 - 84, kH - 44, 84, 32 };

struct Help {
    HWND hwnd = nullptr;
    int dpi = 96;
    bool dark = false;
    std::wstring fontFamily;
    bool holdRefresh = true;
    bool hot = false, down = false;     // the pointer is over "close"; it was pressed there
    bool tracking = false;
};
Help s;     // there is one such window at most

void Redraw()
{
    if (s.hwnd) InvalidateRect(s.hwnd, nullptr, FALSE);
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
    c.Text(label, kLeft, y + 5, 200, 19, dim ? c.t.mute : c.t.text);
    c.Text(remark, kLeft, y + 23, 280, 16, c.t.mute, Canvas::Left, false, 8);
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

void Paint(HDC dc)
{
    Canvas c(dc, s.dpi, ThemeFor(s.dark), s.fontFamily);
    const Theme& t = c.t;
    c.Fill(0, 0, kW, kH, 0, t.win);

    // What a player can ask for on a pad (PadTick in gui.cpp).
    const bool off = !s.holdRefresh;
    c.Text(L"手柄", 14, 10, 100, 28, t.text, Canvas::Left, true);
    c.Text(off ? L"手柄快捷键已经在 config.ini 里关掉（HoldRefresh=0）" : L"按住 LT 和选择，再推右摇杆；只能按着这三样", 114, 10, kW - 128, 28,
        off ? t.warn : t.mute, Canvas::Right, false, 8.5f);
    // The wording of the rows is the user's own.
    const struct { const wchar_t* does; const wchar_t* how; const wchar_t* way; } asks[5] = {
        { L"抢占 1 号并重置手柄", L"适用于无键盘选手且想当主机的情况", L"右摇杆 ↑" },
        { L"让出 1 号并重置手柄", L"适用于无键盘选手且不想当主机的情况", L"右摇杆 ↓" },
        { L"1 号留空并重置手柄", L"长按生效 适用于有键盘玩家的情况", L"右摇杆 ↑ / ↓" },
        { L"切换主队雷达颜色", L"在比赛中快速切换主队雷达颜色", L"右摇杆 ←" },
        { L"切换客队雷达颜色", L"在比赛中快速切换客队雷达颜色", L"右摇杆 →" },
    };
    Card(c, kPadTop, 5 * kPadRow);
    for (int i = 0; i < 5; i++) {
        const float y = kPadTop + i * kPadRow;
        const wchar_t* const keys[5] = { L"LT", L"+", L"选择", L"+", asks[i].way };
        Row(c, y, i == 0, asks[i].does, asks[i].how, off);
        Keys(c, y + 11, keys, 5, off);
    }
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

void OnPointer(HWND hwnd, UINT msg, LPARAM lp)
{
    const float x = GET_X_LPARAM(lp) * 96.0f / s.dpi, y = GET_Y_LPARAM(lp) * 96.0f / s.dpi;
    const bool hot = s.hot, down = s.down;
    bool clicked = false;
    switch (msg) {
    case WM_MOUSEMOVE:
        s.hot = kClose.Has(x, y);
        if (!s.tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            s.tracking = TrackMouseEvent(&track) != 0;
        }
        break;
    case WM_MOUSELEAVE:
        s.hot = false;
        s.tracking = false;
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        s.hot = s.down = kClose.Has(x, y);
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
    else if (s.hot != hot || s.down != down) Redraw();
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
        break;
    case WM_DESTROY:
        Log(L"快捷键窗口: 关闭");
        s.hwnd = nullptr;
        s.hot = s.down = s.tracking = false;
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
    Log(L"快捷键窗口: 打开");
    HWND hwnd = CreateWindowExW(exStyle, kClass, L"快捷键", style, x, y, width, height, host.owner, nullptr, host.inst, nullptr);
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
}

void ShortcutsTheme(bool dark)
{
    if (!s.hwnd || s.dark == dark) return;
    s.dark = dark;
    ApplyTitleBar(s.hwnd, ThemeFor(dark));
    Redraw();
}
