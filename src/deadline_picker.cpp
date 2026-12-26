#include "deadline_picker.h"
#include "panel_ui.h"
#include "color_util.h"
#include "theme.h"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ddl::picker
{
namespace
{
using namespace panelui;
constexpr wchar_t popupClass[] = L"DynamicIslandDeadlinePicker";
constexpr int margin = 12, rowHeight = 34;
constexpr int none = -1, previous = -2, next = -3, today = -4, title = -5, scroll = -6;
constexpr int monthWidth = 280, header = 74, cellWidth = 36, cellHeight = 33;

// Dates here are civil days, not local timestamps. Keeping the calendar
// separate from the clock also handles DST transitions and leap years.
int DaysInMonth(int year, int month)
{
    constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month - 1] + (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
}

SYSTEMTIME ShiftMonth(SYSTEMTIME d, int delta)
{
    const int index = std::clamp(d.wYear * 12 + d.wMonth - 1 + delta, 1970 * 12, 9999 * 12 + 11);
    d.wYear = static_cast<WORD>(index / 12);
    d.wMonth = static_cast<WORD>(index % 12 + 1);
    d.wDay = static_cast<WORD>(std::min<int>(d.wDay, DaysInMonth(d.wYear, d.wMonth)));
    return d;
}

SYSTEMTIME ShiftDay(SYSTEMTIME d, int delta)
{
    FILETIME ft{};
    SystemTimeToFileTime(&d, &ft);
    ULARGE_INTEGER ticks{};
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    ticks.QuadPart += delta * 864000000000LL;
    ft = {ticks.LowPart, ticks.HighPart};
    SYSTEMTIME result{};
    FileTimeToSystemTime(&ft, &result);
    return result;
}

bool SameDate(const SYSTEMTIME& a, const SYSTEMTIME& b)
{
    return a.wYear == b.wYear && a.wMonth == b.wMonth && a.wDay == b.wDay;
}

struct Flyout
{
    HWND window = nullptr, field = nullptr;
    float scale = 1;
    bool calendar = false, months = false, keyboard = false;
    SYSTEMTIME date{}, selected{}, local{};
    int width = 0, height = 0, hot = none, pressed = none, wheel = 0;
    int count = 0, rows = 0, first = 0, cursor = 0, drag = 0;

    int Px(int dip) const { return static_cast<int>(std::lround(scale * dip)); }
    RECT Box(int x, int y, int w, int h) const
    {
        return {Px(margin+x), Px(margin+y), Px(margin+x+w), Px(margin+y+h)};
    }
    RECT Track() const { return Box(width - 12, 12, 11, height - 24); }
    RECT Thumb() const
    {
        auto r = Track();
        const int length = r.bottom - r.top;
        const int size = std::max(Px(20), MulDiv(length, rows, count));
        r.top += MulDiv(first, length - size, count - rows);
        r.bottom = r.top + size;
        return r;
    }
    SYSTEMTIME Day(int cell) const
    {
        auto start = date;
        start.wDay = 1;
        start = ShiftDay(start, 0);
        return ShiftDay(start, cell - (start.wDayOfWeek + 6) % 7);
    }
    RECT Cell(int i) const
    {
        if (!calendar) return Box(7, 7 + (i - first) * rowHeight, width - (count > rows ? 20 : 14), rowHeight);
        if (months) return Box(14 + i % 3 * 84, 56 + i / 3 * 54, 84, 54);
        return Box(14 + i % 7 * cellWidth, header + i / 7 * cellHeight, cellWidth, cellHeight);
    }

    // Painting and hit testing share the same rectangles, even at fractional DPI.
    RECT HeaderButton(int key) const
    {
        if (key == previous) return Box(width - 78, 10, 30, 30);
        if (key == next) return Box(width - 44, 10, 30, 30);
        if (key == today) return Box(width - 132, 10, 48, 30);
        return Box(12, 10, 126, 30);
    }
    int Hit(POINT pt) const
    {
        if (calendar)
        {
            for (int key : {previous, next, today, title})
            {
                RECT r = HeaderButton(key);
                if (PtInRect(&r, pt)) return key;
            }
        }
        else if (count > rows)
        {
            RECT r = Track();
            if (PtInRect(&r, pt)) return scroll;
        }
        const int end = calendar ? (months ? 12 : 42) : first + rows;
        for (int i = calendar ? 0 : first; i < end; ++i)
        {
            RECT r = Cell(i);
            if (PtInRect(&r, pt)) return i;
        }
        return none;
    }

    void DrawCalendar(HDC dc, const Palette& c) const
    {
        for (int key : {previous, next, today, title})
        {
            auto r = HeaderButton(key);
            if (hot == key) Fill(dc, r, c.hover, Px(10));
            if (key == title)
            {
                auto caption = std::to_wstring(date.wYear) + L"年";
                if (!months) caption += std::to_wstring(date.wMonth) + L"月";
                r.left += Px(6);
                Label(dc, r, caption, Px(15), c.text, true);
                Glyph(dc, Box(months ? 79 : 114, 18, 14, 14), Icon::Down, c.muted);
            }
            else if (key == today)
                Label(dc, r, L"今天", Px(13), c.mint, true, DT_CENTER);
            else
            {
                InflateRect(&r, -Px(6), -Px(6));
                Glyph(dc, r, key == previous ? Icon::Back : Icon::Next, c.text);
            }
        }
        if (!months)
            for (int i = 0; i < 7; ++i)
                Label(dc, Box(14 + i * cellWidth, 47, cellWidth, 24),
                      std::wstring(1, L"一二三四五六日"[i]), Px(12), c.muted, false, DT_CENTER);
        for (int i = 0; i < (months ? 12 : 42); ++i)
        {
            auto d = months ? ShiftMonth(date, i + 1 - date.wMonth) : Day(i);
            if (d.wYear < 1970 || d.wYear > 9999) continue;
            const bool chosen = d.wYear == selected.wYear && d.wMonth == selected.wMonth &&
                                (months || d.wDay == selected.wDay);
            const bool focused = hot == i || (keyboard && SameDate(d, date));
            const bool current = !months && SameDate(d, local);
            auto r = Cell(i);
            InflateRect(&r, -Px(months ? 4 : 3), -Px(months ? 7 : 2));
            if (chosen || focused || current)
                Fill(dc, r, chosen ? c.mint : focused ? c.hover : c.active, Px(months ? 12 : 15));
            const auto color = chosen ? c.onMint : current ? c.mint : months || d.wMonth == date.wMonth ?
                               c.text : BlendColor(c.surface, c.muted, 165);
            const auto caption = months ? std::to_wstring(i + 1) + L"月" : std::to_wstring(d.wDay);
            Label(dc, r, caption, Px(13), color, chosen || current, DT_CENTER);
        }
    }

    void DrawList(HDC dc, const Palette& c) const
    {
        const int value = static_cast<int>(SendMessageW(field, CB_GETCURSEL, 0, 0));
        for (int i = first; i < first + rows; ++i)
        {
            RECT r = Cell(i);
            InflateRect(&r, 0, -Px(1));
            bool chosen = value == i;
            if (chosen || i == hot || (keyboard && cursor == i))
                Fill(dc, r, chosen ? c.active : c.hover, Px(10));
            wchar_t label[64]{};
            if (SendMessageW(field, CB_GETLBTEXTLEN, i, 0) >= static_cast<LRESULT>(std::size(label))) continue;
            SendMessageW(field, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(label));
            r.left += Px(11);
            r.right -= Px(25);
            Label(dc, r, label, Px(13), chosen ? c.mint : c.text, chosen);
            if (chosen)
                Glyph(dc, {r.right, (r.top+r.bottom)/2-Px(8), r.right+Px(16), (r.top+r.bottom)/2+Px(8)},
                      Icon::Check, c.mint);
        }
        if (count > rows)
        {
            auto r = Thumb();
            InflateRect(&r, -Px(3), 0);
            Fill(dc, r, pressed == scroll ? c.mint : hot == scroll ? c.muted :
                 BlendColor(c.surface, c.muted, 135), Px(3));
        }
    }
    // Only the small open popup needs per-pixel transparency. Paint the
    // interior with the shared controls, then premultiply the rounded edge.
    void Render() const
    {
        if (!window) return;
        SIZE size{Px(width + 2 * margin), Px(height + 2 * margin)};
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc) return;
        void* bits = nullptr;
        HBITMAP image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!image) { DeleteDC(dc); return; }
        const auto old = SelectObject(dc, image);
        const auto c = Colors();
        const auto edge = BlendColor(c.surface, c.text, 34);
        RECT body = Box(0, 0, width, height);
        Fill(dc, body, edge);
        InflateRect(&body, -1, -1);
        Fill(dc, body, c.surface, Px(16));
        if (calendar) DrawCalendar(dc, c);
        else DrawList(dc, c);
        GdiFlush();
        const int radius = Px(16), pad = Px(margin);
        auto pixels = static_cast<DWORD*>(bits);
        const int shadow = GetThemePalette().dark ? 105 : 48;
        for (int y = 0; y < size.cy; ++y)
        {
            const int dy = std::max(0, pad + radius - std::min<int>(y, size.cy-1-y));
            for (int x = 0; x < size.cx; ++x)
            {
                DWORD& pixel = pixels[y*size.cx+x];
                const int dx = std::max(0, pad + radius - std::min<int>(x, size.cx-1-x));
                if (dx*dx + dy*dy <= radius*radius)
                {
                    pixel |= 0xff000000u;
                    continue;
                }
                const float dist = std::hypot(float(dx), float(dy)) - radius;
                const float fade = std::max(0.f, 1.f - dist / pad);
                const int cover = static_cast<int>(255 * std::max(0.f, 1.f - dist));
                const int alpha = cover + static_cast<int>(shadow * fade * fade * (255-cover) / 255);
                pixel = (DWORD(alpha) << 24) | ((GetRValue(edge)*cover/255) << 16) |
                        ((GetGValue(edge)*cover/255) << 8) | (GetBValue(edge)*cover/255);
            }
        }
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(window, nullptr, nullptr, &size, dc, &origin, 0, &blend, ULW_ALPHA);
        SelectObject(dc, old);
        DeleteObject(image);
        DeleteDC(dc);
    }

    void Commit(int key)
    {
        if (key == none || key == scroll) return;
        HWND target = field;
        if (calendar)
        {
            if (key == previous || key == next)
                date = ShiftMonth(date, (key == previous ? -1 : 1) * (months ? 12 : 1));
            else if (key == title) months = !months;
            else if (months && key >= 0)
            {
                date = ShiftMonth(date, key + 1 - date.wMonth);
                months = false;
            }
            else
            {
                auto choice = key == today ? local : Day(key);
                if (choice.wYear < 1970 || choice.wYear > 9999) return;
                Close();
                DateTime_SetSystemtime(target, GDT_VALID, &choice);
                return;
            }
            hot = none;
            Render();
        }
        else if (key >= 0 && key < count)
        {
            Close();
            SendMessageW(target, CB_SETCURSEL, key, 0);
            SendMessageW(GetParent(target), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(target), CBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(target));
        }
    }

    void Scroll(int delta)
    {
        wheel += delta;
        const int steps = wheel / WHEEL_DELTA;
        wheel %= WHEEL_DELTA;
        if (!steps) return;
        if (calendar) date = ShiftMonth(date, -steps * (months ? 12 : 1));
        else
        {
            first = std::clamp(first - steps * 3, 0, count - rows);
            cursor = std::clamp(cursor, first, first + rows - 1);
        }
        keyboard = false;
        hot = none;
        Render();
    }

    bool Key(WPARAM key)
    {
        if (key == VK_TAB) { Close(); return false; }
        if (key == VK_ESCAPE || key == VK_F4) { Close(); return true; }
        if (key == VK_RETURN || key == VK_SPACE)
        {
            if (!calendar) Commit(cursor);
            else if (months) Commit(date.wMonth - 1);
            else
            {
                auto choice = date;
                HWND target = field;
                Close();
                DateTime_SetSystemtime(target, GDT_VALID, &choice);
            }
            return true;
        }
        int step = 0;
        switch (key)
        {
        case VK_LEFT: step = -1; break;
        case VK_RIGHT: step = 1; break;
        case VK_UP: step = calendar ? (months ? -3 : -7) : -1; break;
        case VK_DOWN: step = calendar ? (months ? 3 : 7) : 1; break;
        case VK_PRIOR: step = -rows; break;
        case VK_NEXT: step = rows; break;
        case VK_HOME: step = calendar ? 1 - date.wDay : -count; break;
        case VK_END: step = calendar ? DaysInMonth(date.wYear, date.wMonth) - date.wDay : count; break;
        default: return true;
        }
        if (calendar)
        {
            if (key == VK_PRIOR || key == VK_NEXT)
                date = ShiftMonth(date, (key == VK_PRIOR ? -1 : 1) * (months ? 12 : 1));
            else if (months)
                date = ShiftMonth(date, key == VK_HOME ? 1-date.wMonth : key == VK_END ? 12-date.wMonth : step);
            else
            {
                auto d = ShiftDay(date, step);
                if (d.wYear >= 1970 && d.wYear <= 9999) date = d;
            }
        }
        else
        {
            cursor = std::clamp(cursor + step, 0, count-1);
            first = std::clamp(first, cursor-rows+1, cursor);
        }
        hot = none;
        keyboard = true;
        Render();
        return true;
    }
};
Flyout popup;

LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto& p = popup;
    const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg)
    {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST:
    {
        POINT client = pt;
        ScreenToClient(hwnd, &client);
        RECT body = p.Box(0,0,p.width,p.height);
        return PtInRect(&body, client) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_MOUSEWHEEL: p.Scroll(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
    case WM_LBUTTONDOWN:
        p.pressed = p.Hit(pt);
        if (p.pressed == none) return 0;
        SetCapture(hwnd);
        if (p.pressed == scroll)
        {
            const auto thumb = p.Thumb();
            p.drag = PtInRect(&thumb, pt) ? pt.y - thumb.top : (thumb.bottom - thumb.top) / 2;
            SendMessageW(hwnd, WM_MOUSEMOVE, wp, lp);
        }
        return 0;
    case WM_CAPTURECHANGED:
        p.pressed = none;
        return 0;
    case WM_LBUTTONUP:
    {
        const int hit = p.Hit(pt);
        const int pressed = p.pressed;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (pressed == scroll) p.Render();
        else if (pressed == hit) p.Commit(hit);
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        if (p.pressed == scroll)
        {
            const auto bar = p.Track(), thumb = p.Thumb();
            const int travel = bar.bottom - bar.top - (thumb.bottom - thumb.top);
            const int index = std::clamp(MulDiv(pt.y-bar.top-p.drag, p.count-p.rows, travel), 0, p.count-p.rows);
            if (index != p.first)
            {
                p.first = index;
                p.cursor = std::clamp(p.cursor, index, index + p.rows - 1);
                p.Render();
            }
            return 0;
        }
        const auto hit = p.Hit(pt);
        if (hit != p.hot || p.keyboard)
        {
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
            p.hot = hit;
            p.keyboard = false;
            p.Render();
        }
        SetCursor(LoadCursorW(nullptr, hit == none ? IDC_ARROW : IDC_HAND));
        return 0;
    }
    case WM_MOUSELEAVE: p.hot = none; p.Render(); return 0;
    case WM_NCDESTROY: popup = {}; break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

bool Active(HWND field)
{
    return popup.window && (!field || popup.field == field);
}

void Close()
{
    if (!Active()) return;
    const HWND field = popup.field;
    DestroyWindow(popup.window);
    if (IsWindow(field)) InvalidateRect(field, nullptr, FALSE);
}

void Refresh() { popup.Render(); }

bool Filter(const MSG& msg)
{
    if (!Active()) return false;
    if (msg.message == WM_KEYDOWN) return popup.Key(msg.wParam);
    if (msg.message == WM_MOUSEWHEEL)
    {
        popup.Scroll(GET_WHEEL_DELTA_WPARAM(msg.wParam));
        return true;
    }
    if (msg.message == WM_SYSKEYDOWN && (msg.wParam == VK_UP || msg.wParam == VK_DOWN))
    {
        Close();
        return true;
    }
    if (msg.message == WM_SYSKEYDOWN || msg.message == WM_NCLBUTTONDOWN ||
        msg.message == WM_RBUTTONDOWN || msg.message == WM_MBUTTONDOWN ||
        (msg.message == WM_LBUTTONDOWN && msg.hwnd != popup.window && msg.hwnd != popup.field))
        Close();
    return false;
}

void Open(HWND field, bool calendar, float scale)
{
    Close();
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = popupClass;
    wc.lpfnWndProc = PopupProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    auto& p = popup;
    p = {};
    p.field = field;
    p.calendar = calendar;
    RECT anchor{};
    GetWindowRect(field, &anchor);
    if (calendar)
    {
        if (DateTime_GetSystemtime(field, &p.selected) != GDT_VALID) return;
        p.date = p.selected;
        GetLocalTime(&p.local);
        p.width = monthWidth;
        p.height = header + 6 * cellHeight + 12;
    }
    else
    {
        p.count = static_cast<int>(SendMessageW(field, CB_GETCOUNT, 0, 0));
        if (p.count <= 0) return;
        p.rows = std::min(7, p.count);
        p.width = std::max(p.count == 4 ? 134 : 112,
                           static_cast<int>(std::lround((anchor.right-anchor.left) / scale)));
        p.height = 14 + p.rows * rowHeight;
        p.cursor = std::max<int>(0, static_cast<int>(SendMessageW(field, CB_GETCURSEL, 0, 0)));
        p.first = std::clamp(p.cursor - p.rows / 2, 0, p.count - p.rows);
    }
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    p.scale = std::min({scale, (work.right-work.left) / float(p.width + margin*2),
                              (work.bottom-work.top) / float(p.height + margin*2)});
    const int w = p.Px(p.width + margin*2), h = p.Px(p.height + margin*2);
    const int x = std::clamp<int>(anchor.left - p.Px(margin), work.left, work.right - w);
    const int below = anchor.bottom - p.Px(margin - 6), above = anchor.top - h + p.Px(margin - 6);
    const int y = std::clamp<int>(below + h > work.bottom && above >= work.top ? above : below,
                                  work.top, work.bottom - h);
    p.window = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, popupClass,
        calendar ? L"选择日期" : L"选择选项", WS_POPUP, x, y, w, h, GetParent(field),
        nullptr, wc.hInstance, nullptr);
    if (!p.window) return;
    p.Render();
    ShowWindow(p.window, SW_SHOWNOACTIVATE);
    InvalidateRect(field, nullptr, FALSE);
}
}
