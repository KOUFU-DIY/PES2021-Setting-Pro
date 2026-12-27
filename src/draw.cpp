#include "draw.h"
#include <dwmapi.h>

using Gdiplus::Color;

namespace {

Color Rgb(unsigned hex)
{
    return Color(255, (BYTE)(hex >> 16), (BYTE)(hex >> 8), (BYTE)hex);
}

Theme MakeDark()
{
    Theme t = {};
    t.dark = true;
    t.win = Rgb(0x15131F); t.card = Rgb(0x1E1B2C); t.line = Rgb(0x2D2942);
    t.text = Rgb(0xECEAF4); t.sub = Rgb(0xA29EB8); t.mute = Rgb(0x6F6B87);
    t.primary = Rgb(0x2FE0A2); t.primaryHover = Rgb(0x52E9B5); t.primaryDown = Rgb(0x25C48C); t.onPrimary = Rgb(0x062B20);
    t.btn = Rgb(0x262238); t.btnHover = Rgb(0x322D49); t.btnDown = Rgb(0x1F1C2E);
    t.sel = Rgb(0x2A2541); t.hover = Rgb(0x242035);
    t.live = Rgb(0x2FE0A2); t.liveBg = Rgb(0x143A30); t.liveText = Rgb(0x62F0BF); t.onLive = Rgb(0x062B20);
    t.badge = Rgb(0x2A2640); t.badgeText = Rgb(0xC3BFD8); t.trackOff = Rgb(0x3A3552); t.knobOff = Rgb(0x8E8AA6);
    t.glyph = Rgb(0xC9C6DA); t.warn = Rgb(0xF2B84B);
    return t;
}

Theme MakeLight()
{
    Theme t = {};
    t.dark = false;
    t.win = Rgb(0xF4F4F8); t.card = Rgb(0xFFFFFF); t.line = Rgb(0xE2E1EC);
    t.text = Rgb(0x1B1830); t.sub = Rgb(0x5F5C74); t.mute = Rgb(0x9D9AB0);
    t.primary = Rgb(0x2B1E6B); t.primaryHover = Rgb(0x3B2C86); t.primaryDown = Rgb(0x221757); t.onPrimary = Rgb(0xFFFFFF);
    t.btn = Rgb(0xFFFFFF); t.btnHover = Rgb(0xF1F0F9); t.btnDown = Rgb(0xE6E4F2);
    t.sel = Rgb(0xEEECF9); t.hover = Rgb(0xF6F5FB);
    t.live = Rgb(0x12B886); t.liveBg = Rgb(0xE1F8EE); t.liveText = Rgb(0x0A7A56); t.onLive = Rgb(0x062B20);
    t.badge = Rgb(0xEFEEF6); t.badgeText = Rgb(0x5F5C74); t.trackOff = Rgb(0xD3D1E0); t.knobOff = Rgb(0xFFFFFF);
    t.glyph = Rgb(0x3A3650); t.warn = Rgb(0xC77700);
    return t;
}

void RoundPath(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float r)
{
    r = std::min(r, std::min(w, h) / 2);
    if (r <= 0) {
        p.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = 2 * r;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

} // namespace

const Theme& ThemeFor(bool dark)
{
    static const Theme darkTheme = MakeDark(), lightTheme = MakeLight();
    return dark ? darkTheme : lightTheme;
}

bool SystemUsesDarkMode()
{
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
        RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void ApplyTitleBar(HWND hwnd, const Theme& t)
{
    // Attribute numbers from dwmapi.h; older systems that do not know them just refuse.
    const BOOL dark = t.dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    const COLORREF caption = RGB(t.win.GetR(), t.win.GetG(), t.win.GetB());
    const COLORREF text = RGB(t.text.GetR(), t.text.GetG(), t.text.GetB());
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof text);
}

GdiplusSession::GdiplusSession()
{
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&token_, &input, nullptr);
}

GdiplusSession::~GdiplusSession()
{
    if (token_) Gdiplus::GdiplusShutdown(token_);
}

Canvas::Canvas(HDC dc, int dpi, const Theme& theme, const std::wstring& fontFamily)
    : t(theme), g_(dc), k_(dpi / 96.0f), family_(fontFamily)
{
    g_.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g_.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g_.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
}

void Canvas::Fill(float x, float y, float w, float h, float r, Color c)
{
    Gdiplus::GraphicsPath p;
    RoundPath(p, x * k_, y * k_, w * k_, h * k_, r * k_);
    Gdiplus::SolidBrush brush(c);
    g_.FillPath(&brush, &p);
}

void Canvas::Stroke(float x, float y, float w, float h, float r, Color c)
{
    Gdiplus::GraphicsPath p;
    RoundPath(p, x * k_, y * k_, w * k_, h * k_, r * k_);
    Gdiplus::Pen pen(c, 1.0f);
    g_.DrawPath(&pen, &p);
}

void Canvas::Text(const std::wstring& s, float x, float y, float w, float h, Color c, Align align, bool bold, float points, bool wrap)
{
    if (s.empty()) return;
    Gdiplus::Font font(family_.c_str(), points * k_ * 96.0f / 72.0f, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat format;
    format.SetAlignment(align == Center ? Gdiplus::StringAlignmentCenter : align == Right ? Gdiplus::StringAlignmentFar : Gdiplus::StringAlignmentNear);
    format.SetLineAlignment(wrap ? Gdiplus::StringAlignmentNear : Gdiplus::StringAlignmentCenter);
    format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    format.SetFormatFlags(wrap ? Gdiplus::StringFormatFlagsLineLimit : Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush brush(c);
    g_.DrawString(s.c_str(), (INT)s.size(), &font, Gdiplus::RectF(x * k_, y * k_, w * k_, h * k_), &format, &brush);
}

float Canvas::TextWidth(const std::wstring& s, bool bold, float points)
{
    if (s.empty()) return 0;
    Gdiplus::Font font(family_.c_str(), points * k_ * 96.0f / 72.0f, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
    format.SetFormatFlags(format.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::RectF box;
    g_.MeasureString(s.c_str(), (INT)s.size(), &font, Gdiplus::PointF(0, 0), &format, &box);
    return box.Width / k_;
}

void Canvas::Dot(float cx, float cy, float r, Color c, bool hollow)
{
    Gdiplus::RectF box((cx - r) * k_, (cy - r) * k_, 2 * r * k_, 2 * r * k_);
    if (hollow) {
        Gdiplus::Pen pen(c, 1.4f * k_);
        g_.DrawEllipse(&pen, box);
    } else {
        Gdiplus::SolidBrush brush(c);
        g_.FillEllipse(&brush, box);
    }
}

void Canvas::Toggle(float x, float y, bool on)
{
    Fill(x, y, 36, 20, 10, on ? t.live : t.trackOff);
    Dot(on ? x + 26 : x + 10, y + 10, 7, on ? Color(255, 255, 255, 255) : t.knobOff);
}

void Canvas::Chevron(float cx, float cy, bool up, Color c)
{
    Gdiplus::Pen pen(c, 1.6f * k_);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    const float d = 5, dy = up ? 3.0f : -3.0f;
    const Gdiplus::PointF pts[3] = {
        Gdiplus::PointF((cx - d) * k_, (cy + dy) * k_), Gdiplus::PointF(cx * k_, (cy - dy) * k_), Gdiplus::PointF((cx + d) * k_, (cy + dy) * k_),
    };
    g_.DrawLines(&pen, pts, 3);
}

void Canvas::Person(float cx, float cy, Color c)
{
    Gdiplus::SolidBrush brush(c);
    g_.FillEllipse(&brush, (cx - 2.4f) * k_, (cy - 5.4f) * k_, 4.8f * k_, 4.8f * k_);
    g_.FillPie(&brush, (cx - 4.4f) * k_, (cy + 0.4f) * k_, 8.8f * k_, 9.6f * k_, 180.0f, 180.0f);
}

void Canvas::Cell(float x, float cy, float fill, Color c)
{
    Gdiplus::GraphicsPath p;
    RoundPath(p, x * k_, (cy - 5) * k_, 18 * k_, 10 * k_, 2.5f * k_);
    Gdiplus::Pen pen(c, 1.3f * k_);
    g_.DrawPath(&pen, &p);
    Fill(x + 18.6f, cy - 2, 2, 4, 1, c);        // the knob at its end
    if (fill > 0) Fill(x + 2, cy - 3, std::max(2.5f, 14 * std::min(fill, 1.0f)), 6, 1, c);
}

void Canvas::Bolt(float cx, float cy, Color c)
{
    static const float kShape[6][2] = { { 1.6f, -5.2f }, { -3.2f, 0.9f }, { -0.4f, 0.9f }, { -1.6f, 5.2f }, { 3.2f, -0.9f }, { 0.4f, -0.9f } };
    Gdiplus::PointF pts[6];
    for (int i = 0; i < 6; i++) pts[i] = Gdiplus::PointF((cx + kShape[i][0]) * k_, (cy + kShape[i][1]) * k_);
    Gdiplus::SolidBrush brush(c);
    g_.FillPolygon(&brush, pts, 6);
}

void Canvas::Icon(HICON icon, float x, float y, float size)
{
    if (!icon) return;
    HDC dc = g_.GetHDC();
    DrawIconEx(dc, (int)(x * k_), (int)(y * k_), icon, (int)(size * k_), (int)(size * k_), 0, nullptr, DI_NORMAL);
    g_.ReleaseHDC(dc);
}

void Canvas::Oval(float cx, float cy, float rx, float ry, Color c)
{
    Gdiplus::SolidBrush brush(c);
    g_.FillEllipse(&brush, Gdiplus::RectF((cx - rx) * k_, (cy - ry) * k_, 2 * rx * k_, 2 * ry * k_));
}

void Canvas::Ring(float cx, float cy, float r, float width, Color c)
{
    Gdiplus::Pen pen(c, width * k_);
    g_.DrawEllipse(&pen, Gdiplus::RectF((cx - r) * k_, (cy - r) * k_, 2 * r * k_, 2 * r * k_));
}

void Canvas::Line(float x1, float y1, float x2, float y2, float width, Color c)
{
    Gdiplus::Pen pen(c, width * k_);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g_.DrawLine(&pen, x1 * k_, y1 * k_, x2 * k_, y2 * k_);
}

void Canvas::Picture(Gdiplus::Image* image, float x, float y, float w, float h, float r, int top, int rows)
{
    if (!image) return;
    Gdiplus::GraphicsPath p;
    RoundPath(p, x * k_, y * k_, w * k_, h * k_, r * k_);
    const Gdiplus::GraphicsState state = g_.Save();
    g_.SetClip(&p);
    g_.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    // (Half a pixel in from the edge of what is taken, or the rows next to it would shine through at the rim.)
    g_.DrawImage(image, Gdiplus::RectF(x * k_, y * k_, w * k_, h * k_), 0.0f, (float)top, (float)image->GetWidth(), (float)rows, Gdiplus::UnitPixel);
    g_.Restore(state);
}
