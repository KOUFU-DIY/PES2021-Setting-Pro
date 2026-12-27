// The look of the self-drawn windows: colours for light and dark, and the few shapes everything is made of.
// Coordinates are given for 96 dpi and scaled to the window's dpi.
#pragma once
#include "common.h"
#include <algorithm>
namespace Gdiplus {
using std::max;     // gdiplus.h expects the min/max macros that NOMINMAX removes
using std::min;
}
#include <gdiplus.h>

struct Theme {
    bool dark;
    Gdiplus::Color win, card, line, text, sub, mute;
    Gdiplus::Color primary, primaryHover, primaryDown, onPrimary;     // the main button
    Gdiplus::Color btn, btnHover, btnDown;                            // other buttons
    Gdiplus::Color sel, hover;                                        // list rows
    Gdiplus::Color live, liveBg, liveText, onLive;                    // a pad with input, switches that are on
    Gdiplus::Color badge, badgeText, trackOff, knobOff, glyph, warn;
};
const Theme& ThemeFor(bool dark);
// Whether Windows is set to dark mode for applications.
bool SystemUsesDarkMode();
// Makes the title bar of a window follow the theme (dark caption, and the window colour on Windows 11).
void ApplyTitleBar(HWND hwnd, const Theme& t);

class GdiplusSession {
public:
    GdiplusSession();
    ~GdiplusSession();

private:
    ULONG_PTR token_ = 0;
};

class Canvas {
public:
    enum Align { Left, Center, Right };

    Canvas(HDC dc, int dpi, const Theme& theme, const std::wstring& fontFamily);
    void Fill(float x, float y, float w, float h, float r, Gdiplus::Color c);
    void Stroke(float x, float y, float w, float h, float r, Gdiplus::Color c);
    // One line, cut with an ellipsis when it does not fit; with wrap, as many lines as fit into the height.
    void Text(const std::wstring& s, float x, float y, float w, float h, Gdiplus::Color c, Align align = Left, bool bold = false,
              float points = 9, bool wrap = false);
    float TextWidth(const std::wstring& s, bool bold = false, float points = 9);
    void Dot(float cx, float cy, float r, Gdiplus::Color c, bool hollow = false);
    void Toggle(float x, float y, bool on);
    void Chevron(float cx, float cy, bool up, Gdiplus::Color c);
    // A small figure, head and shoulders: what stands next to it is a player.
    void Person(float cx, float cy, Gdiplus::Color c);
    // A battery, 21 wide and 10 high, its left end at x: filled as far as `fill` says (0..1).
    void Cell(float x, float cy, float fill, Gdiplus::Color c);
    // A small flash of lightning: what stands next to it is being charged.
    void Bolt(float cx, float cy, Gdiplus::Color c);
    void Icon(HICON icon, float x, float y, float size);
    // An ellipse, filled; the outline of a circle, so wide; a straight line, so wide.
    void Oval(float cx, float cy, float rx, float ry, Gdiplus::Color c);
    void Ring(float cx, float cy, float r, float width, Gdiplus::Color c);
    void Line(float x1, float y1, float x2, float y2, float width, Gdiplus::Color c);
    // A picture into a box with rounded corners: of the picture's rows, the ones from `top` on, `rows` of them.
    void Picture(Gdiplus::Image* image, float x, float y, float w, float h, float r, int top, int rows);

    const Theme& t;

private:
    Gdiplus::Graphics g_;
    float k_;               // dpi / 96
    std::wstring family_;
};
