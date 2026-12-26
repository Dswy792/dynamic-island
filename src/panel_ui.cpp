#include "panel_ui.h"
#include "color_util.h"
#include "theme.h"
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#include <algorithm>
#include <cmath>

namespace panelui
{
// A GDI window region disables DWM's antialiased clipping. Keep the client
// opaque up to the edge and let the compositor own the corners and shadow.
void ApplyFrame(HWND window)
{
    const BOOL dark = GetThemePalette().dark;
    const DWORD corners = 2; // DWMWCP_ROUND
    const DWORD border = 0xfffffffe; // DWMWA_COLOR_NONE
    DwmSetWindowAttribute(window, 20, &dark, sizeof(dark));
    DwmSetWindowAttribute(window, 33, &corners, sizeof(corners));
    DwmSetWindowAttribute(window, 34, &border, sizeof(border));
}

Palette Colors()
{
    const auto& t = GetThemePalette();
    if (t.dark)
        return {RGB(19,20,23), RGB(33,35,40), RGB(45,48,54), RGB(245,246,249),
                RGB(161,166,178), RGB(155,234,205), RGB(14,46,38), RGB(36,65,56),
                RGB(204,190,255), RGB(49,43,67), RGB(255,183,143), RGB(255,153,150)};
    return {t.panelBackground, t.panelSurface, t.panelSurfaceHover, t.panelText,
            RGB(92,98,112), RGB(10,112,86), RGB(255,255,255), RGB(213,244,234),
            RGB(93,63,171), RGB(235,228,255), RGB(166,71,15), RGB(178,46,55)};
}

void Fill(HDC dc, RECT r, COLORREF color, int radius)
{
    if (!radius)
    {
        SetDCBrushColor(dc, color);
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return;
    }
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    SolidBrush brush(GdiColor(color));
    const int d = std::min<int>(radius * 2, std::min(r.right - r.left, r.bottom - r.top) - 1);
    if (d <= 0) return;
    GraphicsPath pathShape;
    pathShape.AddArc(INT(r.left), INT(r.top), d, d, 180.f, 90.f);
    pathShape.AddArc(INT(r.right - d - 1), INT(r.top), d, d, 270.f, 90.f);
    pathShape.AddArc(INT(r.right - d - 1), INT(r.bottom - d - 1), d, d, 0.f, 90.f);
    pathShape.AddArc(INT(r.left), INT(r.bottom - d - 1), d, d, 90.f, 90.f);
    pathShape.CloseFigure();
    g.FillPath(&brush, &pathShape);
}


void Glyph(HDC dc, RECT r, Icon icon, COLORREF color)
{
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(float(r.left), float(r.top));
    g.ScaleTransform((r.right - r.left) / 24.f, (r.bottom - r.top) / 24.f);
    Pen pen(GdiColor(color), 1.85f);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    auto draw = [&](std::initializer_list<PointF> points) {
        g.DrawLines(&pen, points.begin(), static_cast<int>(points.size()));
    };
    switch (icon)
    {
    case Icon::Calendar:
        draw({{4,5},{20,5},{21,6},{21,20},{20,21},{4,21},{3,20},{3,6},{4,5}});
        draw({{7,3},{7,7}}); draw({{17,3},{17,7}}); draw({{3,10},{21,10}});
        draw({{9,15},{11,17},{15,13}}); break;
    case Icon::Clock:
        g.DrawEllipse(&pen, 3, 3, 18, 18); draw({{12,7},{12,12},{16,14}}); break;
    case Icon::Bell:
        g.DrawArc(&pen, 6, 3, 12, 12, 180.f, 180.f);
        draw({{6,9},{6,13},{4,17},{20,17},{18,13},{18,9}});
        g.DrawArc(&pen, 10, 17, 4, 4, 20.f, 140.f); break;
    case Icon::Screen:
        draw({{3,10},{3,5},{8,5}}); draw({{16,5},{21,5},{21,10}});
        draw({{3,14},{3,19},{8,19}}); draw({{16,19},{21,19},{21,14}}); break;
    case Icon::Sparkle:
        draw({{10,4},{12.4f,10},{18,12.5f},{12.4f,15},{10,21},{7.6f,15},{2,12.5f},{7.6f,10},{10,4}});
        draw({{19,2},{19,8}}); draw({{16,5},{22,5}}); break;
    case Icon::Picture:
        g.DrawRectangle(&pen,3,4,18,16); g.DrawEllipse(&pen,7,8,3,3);
        draw({{4,19},{10,14},{13,16},{17,11},{21,15}}); break;
    case Icon::Plus: draw({{4,12},{20,12}}); draw({{12,4},{12,20}}); break;
    case Icon::Back: draw({{15,5},{8,12},{15,19}}); break;
    case Icon::Maximize:
        draw({{6,5},{18,5},{19,6},{19,18},{18,19},{6,19},{5,18},{5,6},{6,5}}); break;
    case Icon::Restore:
        draw({{8,5},{8,4},{20,4},{20,16},{19,16}});
        draw({{4,8},{16,8},{16,20},{4,20},{4,8}}); break;
    case Icon::Close: draw({{5,5},{19,19}}); draw({{5,19},{19,5}}); break;
    case Icon::Check: draw({{4,12},{10,18},{20,6}}); break;
    case Icon::Down: draw({{6,9},{12,15},{18,9}}); break;
    case Icon::Trash:
        draw({{3,6},{21,6}}); draw({{9,6},{9,3},{15,3},{15,6}});
        draw({{5,6},{6,20},{7,21},{17,21},{18,20},{19,6}});
        draw({{10,10},{10,17}}); draw({{14,10},{14,17}}); break;
    case Icon::Circle: g.DrawEllipse(&pen, 2, 2, 20, 20); break;
    case Icon::Undo:
        draw({{9,4},{4,9},{9,14}}); draw({{4,9},{15,9}});
        g.DrawArc(&pen, 10, 9, 10, 10, 270.f, 180.f);
        draw({{15,19},{8,19}}); break;
    case Icon::Power:
        g.DrawArc(&pen, 3, 3, 18, 18, -56.f, 292.f);
        draw({{12,2},{12,12}}); break;
    case Icon::Info:
        g.DrawEllipse(&pen, 2, 2, 20, 20);
        draw({{12,11},{12,17}}); draw({{12,7},{12,7.3f}}); break;
    case Icon::Next: draw({{9,5},{16,12},{9,19}}); break;
    }
}


void Label(HDC dc, RECT r, const std::wstring& text, int pixels, COLORREF color,
           bool bold, UINT align)
{
    if (text.empty()) return;
    using namespace Gdiplus;
    Graphics graphics(dc);
    graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    Font face(L"Microsoft YaHei UI", static_cast<REAL>(pixels),
              bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetAlignment(align == DT_CENTER ? StringAlignmentCenter :
                        align == DT_RIGHT ? StringAlignmentFar : StringAlignmentNear);
    SolidBrush brush(GdiColor(color));
    graphics.DrawString(text.c_str(), -1, &face,
        RectF(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)),
        &format, &brush);
}

namespace
{
struct PromptState
{
    const std::wstring& title;
    const std::wstring& body;
    const wchar_t* action;
    Icon icon;
    bool destructive;
    float scale = 1;
    int height = 0;
    HWND hwnd = nullptr;
    PromptState* previous = nullptr;

    int Px(int dip) const { return static_cast<int>(std::lround(scale * dip)); }
    RECT Box(int x, int y, int w, int h) const { return {Px(x),Px(y),Px(x+w),Px(y+h)}; }
    static constexpr int width = 364;

    void DrawBody(HDC dc, bool measure)
    {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        Font font(L"Microsoft YaHei UI", float(Px(14)), FontStyleRegular, UnitPixel);
        StringFormat format;
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        RectF area(float(Px(24)), float(Px(78)), float(Px(width-48)), float(Px(340)));
        if (measure)
        {
            RectF bounds;
            g.MeasureString(body.c_str(), -1, &font, area, &format, &bounds);
            height = 170 + std::clamp(static_cast<int>(std::ceil(bounds.Height / scale)), 40, 340);
            return;
        }
        area.Height = float(Px(height - 162));
        SolidBrush brush(GdiColor(Colors().text));
        g.DrawString(body.c_str(), -1, &font, area, &format, &brush);
    }

    void Init(HWND window)
    {
        hwnd = window;
        HWND owner = GetWindow(hwnd, GW_OWNER);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& work = monitor.rcWork;
        RECT anchor{};
        if (!GetWindowRect(owner, &anchor) || anchor.right - anchor.left < 280)
            anchor = work;
        scale = std::min({GetDpiForWindow(owner) / 96.f, (work.right-work.left-16) / float(width),
                          (work.bottom-work.top-16) / 510.f});
        HDC dc = GetDC(hwnd);
        DrawBody(dc, true);
        ReleaseDC(hwnd, dc);
        int w = Px(width), h = Px(height);
        const int x = std::clamp((anchor.left+anchor.right-w)/2, work.left, work.right-w);
        const int y = std::clamp((anchor.top+anchor.bottom-h)/2, work.top, work.bottom-h);
        SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        ApplyFrame(hwnd);
        SetWindowTextW(hwnd, title.c_str());
        auto button = [&](int id, const wchar_t* text, int left, int buttonWidth) {
            return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                BS_OWNERDRAW, Px(left), Px(height-64), Px(buttonWidth), Px(42), hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        };
        HWND cancel = destructive ? button(IDCANCEL, L"取消", 24, 152) : nullptr;
        HWND ok = button(IDOK, action, destructive ? 188 : 24, destructive ? 152 : 316);
        SendMessageW(hwnd, DM_SETDEFID, destructive ? IDCANCEL : IDOK, 0);
        SetFocus(cancel ? cancel : ok);
    }

    void Paint(HDC dc)
    {
        const auto c = Colors();
        const auto tone = destructive ? c.red : c.mint;
        Fill(dc, Box(0,0,width,height), c.bg);
        Fill(dc, Box(24,22,40,40), BlendColor(c.bg, tone, 36), Px(14));
        Glyph(dc, Box(34,32,20,20), icon, tone);
        Label(dc, Box(75,22,width-96,40), title, Px(18), c.text, true);
        DrawBody(dc, false);
    }

    void Button(const DRAWITEMSTRUCT& d)
    {
        const auto c = Colors();
        const bool cancel = d.CtlID == IDCANCEL;
        auto color = cancel ? c.text : destructive ?
            (GetThemePalette().dark ? RGB(64,19,22) : RGB(255,255,255)) : c.onMint;
        auto fill = cancel ? c.hover : destructive ? c.red : c.mint;
        if (d.itemState & ODS_SELECTED) fill = BlendColor(fill, c.text, 42);
        Fill(d.hDC, d.rcItem, c.bg);
        Fill(d.hDC, d.rcItem, fill, Px(21));
        Label(d.hDC, d.rcItem, cancel ? L"取消" : action, Px(14), color, true, DT_CENTER);
        if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT))
        {
            const LONG cx = d.rcItem.right / 2;
            Fill(d.hDC, {cx-Px(8),Px(34),cx+Px(8),Px(36)}, color, Px(1));
        }
    }
};

PromptState* current = nullptr;

INT_PTR CALLBACK PromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* state = reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (msg == WM_INITDIALOG)
    {
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        reinterpret_cast<PromptState*>(lp)->Init(hwnd);
        return FALSE;
    }
    if (!state) return FALSE;
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        state->Paint(dc);
        EndPaint(hwnd, &ps);
        return TRUE;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_DRAWITEM: state->Button(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) != IDOK && LOWORD(wp) != IDCANCEL) break;
        EndDialog(hwnd, LOWORD(wp));
        return TRUE;
    case WM_CLOSE: EndDialog(hwnd, IDCANCEL); return TRUE;
    case WM_NCDESTROY: state->hwnd = nullptr; break;
    }
    return FALSE;
}
}

bool Prompt(HWND owner, const std::wstring& title, const std::wstring& body,
            const wchar_t* action, Icon icon, bool destructive)
{
    // The empty dialog template gives us modal input, Tab and Esc handling.
    struct alignas(DWORD) Template { DLGTEMPLATE dlg; WORD menu, cls, title; } layout{};
    layout.dlg.style = WS_POPUP | WS_CLIPCHILDREN | DS_NOIDLEMSG;
    layout.dlg.dwExtendedStyle = WS_EX_TOOLWINDOW;
    PromptState state{title, body, action, icon, destructive};
    state.previous = current;
    current = &state;
    const auto choice = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dlg, owner,
        PromptProc, reinterpret_cast<LPARAM>(&state));
    current = state.previous;
    return choice == IDOK;
}

void RefreshPrompts()
{
    for (auto* state = current; state; state = state->previous)
        if (state->hwnd)
        {
            ApplyFrame(state->hwnd);
            RedrawWindow(state->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
}
}
