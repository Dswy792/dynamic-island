#include "deadlines.h"
#include "deadline_input.h"
#include "deadline_picker.h"
#include "app_state.h"
#include "layout.h"
#include "color_util.h"
#include "panel_ui.h"
#include "theme.h"

#include <windowsx.h>
#include <deque>

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <limits>

#pragma comment(lib, "comdlg32.lib")

namespace ddl
{
namespace
{
constexpr wchar_t panelClass[] = L"DynamicIslandDeadlines";
constexpr wchar_t alertClass[] = L"DynamicIslandDeadlineAlert";
constexpr int width = 448, height = 492;
enum Control
{
    SortPicker = 90, LevelFirst, LevelLast = LevelFirst + 5,
    Zoom = 98, Undo, List, NewTask, Batch, Title, Due, Tomorrow, Notice, Full, SaveTask,
    Complete, Remove, Source, Image, Back, Archive, Import,
    Acknowledge, Finish, Hour, Minute, DayBefore, HalfDayBefore, TwoHoursBefore, HourBefore,
    Days, Hours, Minutes, AddOffset, ApplyOffsets, Close, Choice
};

HWND owner = nullptr, panel = nullptr, alert = nullptr, hovered = nullptr;
std::vector<Task> tasks;
// Tasks are only appended or removed here. Undo in reverse order restores
// earlier indices before they are used. Never store the sorted list row.
struct Change
{
    int index;
    bool deleted;
    Task before;
};
std::deque<Change> history;
enum class Area { None, Check, Body, Delete };
struct RowHit
{
    int index = -1;
    Area area = Area::None;
    int row = -1;
};
RowHit hotRow, pressedRow;
constexpr int rowHeight = 76;
constexpr int actionWidth = 46;
ULONGLONG clearStatusAt = 0;
std::wstring path;
bool readable = true;
int editing = -1, active = -1;
int editPriority = defaultPriority;
SortMode sortMode = SortMode::Balanced;
Time nextRanking = 0;
bool resizing = false;
Time nextEvent = 0;
enum class Page { Home, Edit, Smart, Offsets };
constexpr int quick[] = {1440, 720, 120, 60};
constexpr int presets[] = {10080, 4320, 2880, 1440, 720, 360, 120, 60, 30, 15, 5, 0};
std::vector<int> ordinary, urgent, selection, choices;
int picking = Notice;

bool Contains(const std::vector<int>& values, int value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::wstring OffsetLabel(int value)
{
    if (!value) return L"截止时";
    std::wstring s;
    if (value >= 1440) s += std::to_wstring(value / 1440) + L"天";
    if (value / 60 % 24) s += std::to_wstring(value / 60 % 24) + L"小时";
    if (value % 60) s += std::to_wstring(value % 60) + (value >= 60 ? L"分" : L"分钟");
    return s;
}
Page page = Page::Home;
bool archive = false;
std::wstring status;
bool warning = false;
float scale = 1, alertScale = 1;
int viewWidth = width, viewHeight = height;
int normalWidth = width, normalHeight = height;
HFONT font = nullptr;
std::string attachment;
std::shared_ptr<Extraction> job;

int Px(int dip) { return static_cast<int>(std::lround(dip * scale)); }
RECT Box(int x, int y, int w, int h)
{
    return {Px(x), Px(y), Px(x + w), Px(y + h)};
}
HWND Item(int id) { return GetDlgItem(panel, id); }
void Set(int id, const std::wstring& s) { SetWindowTextW(Item(id), s.c_str()); }
std::wstring Text(int id)
{
    HWND wnd = Item(id);
    std::wstring s(GetWindowTextLengthW(wnd) + 1, L'\0');
    s.resize(GetWindowTextW(wnd, s.data(), static_cast<int>(s.size())));
    const auto first = s.find_first_not_of(L" \r\n\t　");
    if (first == s.npos) return {};
    return s.substr(first, s.find_last_not_of(L" \r\n\t　") - first + 1);
}

using panelui::Fill;
using panelui::Label;
using panelui::Icon;
using panelui::Glyph;
using panelui::Colors;

// Only the UI thread paints. Reuse a small scratch surface across panels,
// rows and controls. Large maximized frames are released after the blit.
struct PaintBuffer
{
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    int cx = 0, cy = 0;
    bool busy = false;

    void Reset()
    {
        if (original) SelectObject(dc, original);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        *this = {};
    }

    bool Prepare(int w, int h)
    {
        if (busy) return false;
        if (cx >= w && cy >= h) return true;
        Reset();
        w = (w + 63) & ~63;
        h = (h + 63) & ~63;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        dc = CreateCompatibleDC(nullptr);
        if (dc) bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap) original = SelectObject(dc, bitmap);
        if (!original) { Reset(); return false; }
        cx = w;
        cy = h;
        return true;
    }

    template<class Draw> void Paint(HDC target, RECT dirty, Draw draw)
    {
        if (!target || IsRectEmpty(&dirty)) return;
        const int w = dirty.right - dirty.left, h = dirty.bottom - dirty.top;
        if (target == dc || !Prepare(w, h)) { draw(target); return; }
        busy = true;
        const int saved = SaveDC(dc);
        if (saved)
        {
            SetViewportOrgEx(dc, -dirty.left, -dirty.top, nullptr);
            IntersectClipRect(dc, dirty.left, dirty.top, dirty.right, dirty.bottom);
            draw(dc);
            if (!BitBlt(target, dirty.left, dirty.top, w, h, dc, dirty.left, dirty.top, SRCCOPY))
                draw(target);
            RestoreDC(dc, saved);
        }
        else draw(target);
        busy = false;
        if (static_cast<long long>(cx) * cy > 1024 * 1024) Reset();
    }
};
PaintBuffer buffer;

void PaintField(HWND hwnd)
{
    PAINTSTRUCT ps{};
    HDC target = BeginPaint(hwnd, &ps);
    buffer.Paint(target, ps.rcPaint, [&](HDC dc) {
        SendMessageW(hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    });
    EndPaint(hwnd, &ps);
}

HFONT MakeFont(int pixels, bool bold)
{
    return CreateFontW(-pixels, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
}

// Keep the header on the window edges. Lists and text use the extra height,
// while short forms stay together in the middle of a large work area.
struct PanelLayout
{
    bool form = page == Page::Edit || page == Page::Offsets;
    int extra = std::min(viewWidth - width, form ? 220 : 520);
    int left = (viewWidth - extra - width) / 2;
    int down = (viewHeight - height) / (form ? 2 : 1);

    RECT field(int x, int y, int w, int h) const
    {
        auto at = [&](int v) { return left + v + MulDiv(v - 24, extra, 400); };
        return {Px(at(x)), Px(y + down), Px(at(x + w)), Px(y + down + h)};
    }
};

int VisibleRows(HWND list)
{
    RECT r{};
    GetClientRect(list, &r);
    const int itemHeight = static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
    return std::max<int>(1, r.bottom / std::max(1, itemHeight));
}

// The native controls still own the rows, selection and text caret. Draw a
// thumb in the panel gutter only when content overflows the viewport.
struct ScrollBar
{
    RECT track{};
    int first = 0, limit = 0, thumb = 0, travel = 0, top = 0;
};
int textLineHeight = 1;
int dragOffset = -1, wheelRemainder = 0;
bool scrollHot = false;

ScrollBar CurrentBar()
{
    ScrollBar bar;
    if (page != Page::Home && page != Page::Smart) return bar;
    const bool list = page == Page::Home;
    HWND target = Item(list ? List : Source);
    if (!target) return bar;
    RECT r{};
    GetWindowRect(target, &r);
    MapWindowPoints(nullptr, panel, reinterpret_cast<POINT*>(&r), 2);
    bar.track = {r.right, r.top + Px(5), r.right + Px(list ? 16 : 12), r.bottom - Px(5)};
    int visible = 0;
    if (list) visible = VisibleRows(target);
    else
    {
        RECT text{};
        SendMessageW(target, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
        visible = std::max<int>(1, (text.bottom - text.top) / textLineHeight);
    }
    const int total = static_cast<int>(SendMessageW(target, list ? LB_GETCOUNT : EM_GETLINECOUNT, 0, 0));
    const int length = bar.track.bottom - bar.track.top;
    bar.first = static_cast<int>(SendMessageW(target, list ? LB_GETTOPINDEX : EM_GETFIRSTVISIBLELINE, 0, 0));
    if (total <= visible || length <= Px(28)) return bar;
    bar.limit = total - visible;
    bar.thumb = std::clamp(MulDiv(length, visible, total), Px(26), length - 1);
    bar.travel = length - bar.thumb;
    bar.top = bar.track.top + MulDiv(std::clamp(bar.first, 0, bar.limit), bar.travel, bar.limit);
    return bar;
}

void ScrollTo(const ScrollBar& bar, int first)
{
    first = std::clamp(first, 0, bar.limit);
    if (first == bar.first) return;
    if (page == Page::Home) SendMessageW(Item(List), LB_SETTOPINDEX, first, 0);
    else SendMessageW(Item(Source), EM_LINESCROLL, 0, first - bar.first);
    InvalidateRect(panel, &bar.track, FALSE);
}

void ScrollWheel(WPARAM wp)
{
    const auto bar = CurrentBar();
    if (!bar.limit) return;
    wheelRemainder += GET_WHEEL_DELTA_WPARAM(wp);
    const int ticks = wheelRemainder / WHEEL_DELTA;
    wheelRemainder %= WHEEL_DELTA;
    ScrollTo(bar, bar.first - ticks * (page == Page::Home ? 1 : 3));
}

void PaintScrollBar(HDC dc)
{
    const auto bar = CurrentBar();
    if (!bar.limit) return;
    const auto colors = Colors();
    const int cx = (bar.track.left + bar.track.right) / 2;
    const int half = std::max(2, Px(scrollHot || dragOffset >= 0 ? 3 : 2));
    const auto color = dragOffset >= 0 ? colors.mint : scrollHot ? colors.muted :
        BlendColor(colors.bg, colors.muted, 145);
    Fill(dc, {cx - half, bar.top, cx + half, bar.top + bar.thumb}, color, half);
}

void Arrange()
{
    const PanelLayout p;
    // Commit one layout before invalidating anything. In particular avoid
    // synchronously painting a combo box while its neighbours are moving.
    struct Placement { HWND child; RECT rect; };
    Placement changes[std::size(presets) + 16 + 20]; // presets, custom offsets and fixed controls
    int count = 0;
    auto move = [&](int id, RECT r) {
        HWND child = Item(id);
        RECT before{};
        GetWindowRect(child, &before);
        MapWindowPoints(nullptr, panel, reinterpret_cast<POINT*>(&before), 2);
        const bool combo = id == SortPicker || id == Hour || id == Minute || (id >= Days && id <= Minutes);
        if (before.left == r.left && before.top == r.top && before.right == r.right &&
            (combo || before.bottom == r.bottom)) return;
        changes[count++] = {child, r};
    };
    move(Close, Box(viewWidth - 58, 20, 34, 34));
    move(Zoom, Box(viewWidth - 100, 20, 34, 34));
    move(Back, Box(24, 20, 34, 34));
    if (page == Page::Home)
    {
        move(SortPicker, Box(viewWidth - 252, 20, 85, 156));
        move(Archive, Box(viewWidth - 166, 20, 64, 34));
        move(Undo, Box(p.left + p.extra + 346, 383 + p.down, 64, 28));
        RECT list = Box(p.left + 24, 69, 400 + p.extra, 4 * rowHeight + p.down);
        // Distribute the spare height between complete cards instead of
        // leaving a clipped row and a partially clickable delete button.
        const int available = std::max<int>(list.bottom - list.top, 4 * Px(rowHeight));
        const int rows = available / Px(rowHeight);
        const int itemHeight = std::min(255, available / rows);
        list.bottom = list.top + rows * itemHeight;
        if (SendMessageW(Item(List), LB_GETITEMHEIGHT, 0, 0) != itemHeight)
            SendMessageW(Item(List), LB_SETITEMHEIGHT, 0, itemHeight);
        move(List, list);
        move(Batch, p.field(24, 424, 194, 44));
        move(NewTask, p.field(230, 424, 194, 44));
    }
    else if (page == Page::Smart)
    {
        move(Source, Box(p.left + 32, 127, 378 + p.extra, 217 + p.down));
        move(Image, p.field(24, 424, 150, 44));
        move(Import, p.field(186, 424, 238, 44));
    }
    else if (page == Page::Edit)
    {
        move(Title, Box(p.left + 30, 104 + p.down, 388 + p.extra, 20));
        move(Tomorrow, Box(p.left + p.extra + 332, 137 + p.down, 92, 29));
        move(Due, p.field(24, 168, 184, 40));
        move(Hour, p.field(216, 168, 100, 234));
        move(Minute, p.field(324, 168, 100, 234));
        for (int i = 0; i <= 5; ++i)
            move(LevelFirst + i, p.field(100 + 55 * i, 218, 49, 32));
        for (int i = 0; i < 4; ++i)
            move(DayBefore + i, p.field(100 + (i % 2) * 93, 284 + (i / 2) * 53, 86, 38));
        move(Notice, p.field(286, 284, 138, 38));
        move(Full, p.field(286, 337, 138, 38));
        move(SaveTask, editing < 0 ? p.field(24, 424, 400, 44) : p.field(246, 424, 178, 44));
        move(Complete, p.field(98, 424, 138, 44));
        move(Remove, p.field(24, 424, 65, 44));
    }
    else
    {
        const int rows = (static_cast<int>(choices.size()) + 3) / 4;
        const int step = std::min(54, 207 / std::max(1, rows));
        for (int i = 0; i < static_cast<int>(choices.size()); ++i)
            move(Choice + i, p.field(24 + i % 4 * 102, 107 + i / 4 * step, 94, step - 7));
        move(Days, p.field(24, 344, 91, 234));
        move(Hours, p.field(122, 344, 96, 234));
        move(Minutes, p.field(225, 344, 96, 234));
        move(AddOffset, p.field(328, 344, 96, 40));
        move(ApplyOffsets, p.field(24, 424, 400, 44));
    }
    constexpr UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOCOPYBITS;
    HDWP batch = count ? BeginDeferWindowPos(count) : nullptr;
    for (int i = 0; batch && i < count; ++i)
    {
        const auto& r = changes[i].rect;
        batch = DeferWindowPos(batch, changes[i].child, nullptr,
                               r.left, r.top, r.right - r.left, r.bottom - r.top, flags);
    }
    if (count && (!batch || !EndDeferWindowPos(batch)))
        for (int i = 0; i < count; ++i)
        {
            const auto& r = changes[i].rect;
            SetWindowPos(changes[i].child, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, flags);
        }
    for (int i = 0; i < count; ++i)
    {
        const HWND child = changes[i].child;
        const int id = GetDlgCtrlID(child);
        if (id != SortPicker && id != Hour && id != Minute && (id < Days || id > Minutes)) continue;
        const int wanted = Px(id == SortPicker ? 30 : 36);
        if (SendMessageW(child, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0) != wanted)
            SendMessageW(child, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), wanted);
    }
    if (page == Page::Home)
    {
        const auto bar = CurrentBar();
        if (bar.first > bar.limit) ScrollTo(bar, bar.limit);
    }
    if (page == Page::Smart)
    {
        RECT r{};
        GetClientRect(Item(Source), &r);
        InflateRect(&r, -Px(8), -Px(6));
        SendMessageW(Item(Source), EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&r));
    }
    // Let the size loop coalesce geometry changes. The parent draws all
    // moved controls into the same frame, including the newly exposed area.
    RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
    if (page == Page::Edit || page == Page::Smart)
        if (HWND edit = Item(page == Page::Edit ? Title : Source))
            InvalidateRect(edit, nullptr, FALSE);
}

bool CanShowUndo()
{
    return page == Page::Home && !history.empty() && status.empty() && readable;
}

void Status(const std::wstring& s = {}, bool error = false)
{
    status = s;
    warning = error;
    clearStatusAt = page == Page::Home && !s.empty() ? GetTickCount64() + 3500 : 0;
    if (!panel) return;
    const HWND undo = Item(Undo);
    if (CanShowUndo() != !!(GetWindowLongPtrW(undo, GWL_STYLE) & WS_VISIBLE))
        ShowWindow(undo, CanShowUndo() ? SW_SHOWNA : SW_HIDE);
    const PanelLayout p;
    const auto footer = Box(p.left + 24, 378 + p.down, 400 + p.extra, 43);
    InvalidateRect(panel, &footer, FALSE);
    if (page == Page::Offsets)
    {
        const auto count = p.field(300, 72, 124, 24);
        InvalidateRect(panel, &count, FALSE);
    }
}

void RefreshList(bool timed = false)
{
    if (!panel || page != Page::Home) return;
    HWND list = Item(List);
    const auto now = Now();
    nextRanking = sortMode == SortMode::Balanced ? now + 30 : 0;
    std::vector<int> order;
    for (int i = 0; i < static_cast<int>(tasks.size()); ++i)
    {
        if (tasks[i].done != archive) continue;
        order.push_back(i);
        if (sortMode == SortMode::Remaining && tasks[i].due >= now &&
            (!nextRanking || tasks[i].due + 1 < nextRanking))
            nextRanking = tasks[i].due + 1;
    }
    std::stable_sort(order.begin(), order.end(), [now](int a, int b) {
        return TaskBefore(tasks[a], tasks[b], sortMode, now);
    });
    if (timed && SendMessageW(list, LB_GETCOUNT, 0, 0) == static_cast<LRESULT>(order.size()))
    {
        size_t i = 0;
        while (i < order.size() && SendMessageW(list, LB_GETITEMDATA, i, 0) == order[i]) ++i;
        if (i == order.size()) return;
    }
    const auto top = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
    const auto selected = SendMessageW(list, LB_GETCURSEL, 0, 0);
    const auto keep = timed && selected != LB_ERR ? SendMessageW(list, LB_GETITEMDATA, selected, 0) : LB_ERR;
    hotRow = pressedRow = {};
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (int i : order)
    {
        const auto row = SendMessageW(list, LB_ADDSTRING, 0, i);
        if (i == keep) SendMessageW(list, LB_SETCURSEL, row, 0);
    }
    if (!order.empty() && top > 0)
        SendMessageW(list, LB_SETTOPINDEX, std::min<size_t>(top, order.size() - 1), 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    ShowWindow(list, order.empty() ? SW_HIDE : SW_SHOWNA);
    InvalidateRect(list, nullptr, FALSE);
    InvalidateRect(panel, nullptr, FALSE);
}

void PaintPanel(HDC dc)
{
    const auto c = Colors();
    RECT client{};
    GetClientRect(panel, &client);
    Fill(dc, client, c.bg);
    const PanelLayout p;
    const bool home = page == Page::Home;
    const auto title = home ? (archive ? L"已完成" : L"我的待办") :
        page == Page::Smart ? L"智能整理" : page == Page::Offsets ?
        (picking == Notice ? L"普通提醒" : L"全屏提醒") :
        editing < 0 ? L"新建待办" : L"编辑待办";
    Label(dc, Box(68, 18, 220, 38), title, Px(20), c.text, true);
    if (home)
    {
        Fill(dc, Box(24, 20, 34, 34), c.active, Px(12));
        Glyph(dc, Box(31, 27, 20, 20), Icon::Calendar, c.mint);
        const auto count = SendMessageW(Item(List), LB_GETCOUNT, 0, 0);
        if (count)
        {
            RECT badge = Box(archive ? 136 : 155, 25, 34, 24);
            Fill(dc, badge, c.surface, Px(12));
            Label(dc, badge, std::to_wstring(count), Px(12), c.muted, true, DT_CENTER);
        }
        else
        {
            Fill(dc, Box(188 + (viewWidth - width) / 2, 152 + (viewHeight - height) / 2, 72, 72), c.active, Px(26));
            Glyph(dc, Box(206 + (viewWidth - width) / 2, 170 + (viewHeight - height) / 2, 36, 36), Icon::Calendar, c.mint);
            Glyph(dc, Box(259 + (viewWidth - width) / 2, 142 + (viewHeight - height) / 2, 19, 19), Icon::Sparkle, c.lilac);
            Label(dc, Box(24 + (viewWidth - width) / 2, 242 + (viewHeight - height) / 2, 400, 30), archive ? L"暂无已完成事项" : L"暂无待办",
                  Px(18), c.text, true, DT_CENTER);
            if (!archive)
                Label(dc, Box(24 + (viewWidth - width) / 2, 277 + (viewHeight - height) / 2, 400, 24), L"新建一项，或从文字和图片中整理",
                      Px(13), c.muted, false, DT_CENTER);
        }
    }
    else if (page == Page::Edit)
    {
        Label(dc, p.field(24, 66, 100, 22), L"事项", Px(13), c.muted);
        Fill(dc, p.field(24, 93, 400, 42), c.surface, Px(12));
        Label(dc, p.field(24, 139, 112, 26), L"截止时间", Px(13), c.muted);
        Label(dc, p.field(24, 218, 75, 32), L"优先级", Px(13), c.muted);
        Label(dc, p.field(24, 255, 100, 24), L"提前提醒", Px(13), c.muted);
        Glyph(dc, Box(p.left + 25, 294 + p.down, 18, 18), Icon::Bell, c.mint);
        Glyph(dc, Box(p.left + 25, 347 + p.down, 18, 18), Icon::Screen, c.lilac);
        Label(dc, p.field(50, 284, 52, 38), L"普通", Px(14), c.text);
        Label(dc, p.field(50, 337, 52, 38), L"全屏", Px(14), c.text);
    }
    else if (page == Page::Offsets)
    {
        Label(dc, p.field(24, 72, 265, 24), L"提前时间", Px(13), c.muted);
        Label(dc, p.field(300, 72, 124, 24), L"已选 " + std::to_wstring(selection.size()) + L" 项",
              Px(13), c.mint, false, DT_RIGHT);
        Label(dc, p.field(24, 313, 320, 24), L"自定义", Px(13), c.muted);
    }
    else
    {
        Glyph(dc, Box(p.left + 25, 79, 18, 18), Icon::Sparkle, c.lilac);
        Label(dc, Box(p.left + 49, 75, 371 + p.extra, 27), L"粘贴文字或截图，自动拆分多条待办", Px(13), c.muted);
        Fill(dc, Box(p.left + 24, 116, 400 + p.extra, 241 + p.down), c.surface, Px(16));
        Label(dc, Box(p.left + 24, 363 + p.down, 400 + p.extra, 24), g_settings.ddlApiBase.empty() ?
              L"本机识别  ·  仅有日期时默认 23:59" :
              L"确认后发送至已配置的模型  ·  " + g_settings.ddlModel, Px(12), c.muted);
    }
    if (CanShowUndo())
    {
        const auto& change = history.back();
        const auto& previous = change.before;
        const auto caption = change.deleted ? L"已删除" : previous.done ? L"已恢复" : L"已完成";
        const auto tone = change.deleted ? c.red : c.mint;
        Fill(dc, Box(p.left + 24, 379 + p.down, 400 + p.extra, 37), c.surface, Px(14));
        Glyph(dc, Box(p.left + 37, 389 + p.down, 17, 17), change.deleted ? Icon::Trash :
              previous.done ? Icon::Undo : Icon::Check, tone);
        Label(dc, Box(p.left + 61, 380 + p.down, 276 + p.extra, 35), caption + std::wstring(L" · ") + previous.title,
              Px(13), c.text);
    }
    else if (!status.empty() || !readable)
    {
        const auto tone = warning || !readable ? c.red : c.mint;
        Fill(dc, Box(p.left + 24, 387 + p.down, 400 + p.extra, 32), BlendColor(c.bg, tone, 20), Px(13));
        Label(dc, Box(p.left + 32, 387 + p.down, 384 + p.extra, 32), readable ? status : L"数据读取失败，已禁止覆盖原文件",
              Px(12), tone, false, DT_CENTER);
    }
}

std::wstring DisplayDue(Time due)
{
    auto value = LocalTime(due);
    if (due % 60) value += (due % 60 < 10 ? L":0" : L":") + std::to_wstring(due % 60);
    return value;
}

COLORREF PriorityColor(int level, const panelui::Palette& c)
{
    return level == 5 ? c.red : level == 4 ? c.peach : level == 3 ? c.mint :
           level == 2 ? c.lilac : c.muted;
}

void DrawControl(const DRAWITEMSTRUCT& d)
{
    const auto c = Colors();
    const auto dc = d.hDC;
    RECT r = d.rcItem;
    const auto id = d.CtlID;
    if (id == List)
    {
        Fill(dc, r, c.bg);
        if (d.itemID == UINT(-1) || d.itemData >= tasks.size()) return;
        const auto& task = tasks[d.itemData];
        const auto remaining = task.due - Now();
        const auto tone = task.done ? c.muted : remaining <= 7200 ? c.peach : c.mint;
        const auto area = hotRow.index == static_cast<int>(d.itemData) ? hotRow.area : Area::None;
        InflateRect(&r, 0, -Px(4));
        Fill(dc, r, (d.itemState & ODS_SELECTED) || area == Area::Body ? c.hover : c.surface, Px(16));
        const int cy = (r.top + r.bottom) / 2;
        const int check = r.left + Px(actionWidth / 2), trash = r.right - Px(actionWidth / 2);
        auto square = [&](int x, int half) -> RECT {
            return {x-Px(half),cy-Px(half),x+Px(half),cy+Px(half)};
        };
        if (task.done)
        {
            Fill(dc, square(check, 11), c.mint, Px(11));
            Glyph(dc, square(check, 8), Icon::Check, c.onMint);
        }
        else
        {
            if (area == Area::Check) Fill(dc, square(check, 11), c.active, Px(11));
            Glyph(dc, square(check, 12), Icon::Circle, area == Area::Check ? c.mint : c.muted);
            if (area == Area::Check) Glyph(dc, square(check, 7), Icon::Check, c.mint);
        }
        if (area == Area::Delete)
            Fill(dc, square(trash, 16), BlendColor(c.surface, c.red, 35), Px(11));
        Glyph(dc, square(trash, 10), Icon::Trash, area == Area::Delete ? c.red : c.muted);
        const LONG left = r.left + Px(actionWidth), right = r.right - Px(actionWidth);
        const auto accent = task.done ? c.muted : PriorityColor(task.priority, c);
        RECT badge{right-Px(33),cy-Px(10),right,cy+Px(10)};
        Fill(dc, badge, BlendColor(c.surface, accent, 31), Px(8));
        Label(dc, badge, L"P" + std::to_wstring(task.priority), Px(11), accent, true, DT_CENTER);
        Label(dc, {left,cy-Px(23),right-Px(39),cy+Px(2)}, task.title, Px(15),
              task.done ? c.muted : c.text, true);
        const LONG split = left + Px(task.due % 60 ? 146 : 125);
        Label(dc, {left,cy+Px(3),split,cy+Px(23)}, DisplayDue(task.due), Px(12), c.muted);
        Label(dc, {split+Px(4),cy+Px(3),right-Px(37),cy+Px(23)},
              task.done ? L"已完成" : Remaining(remaining), Px(12), tone);
        return;
    }
    if (id >= LevelFirst && id <= LevelLast)
    {
        const int level = static_cast<int>(id) - LevelFirst;
        const bool selected = editPriority == level;
        const auto accent = PriorityColor(level, c);
        const bool over = d.hwndItem == hovered || (d.itemState & (ODS_SELECTED | ODS_FOCUS));
        Fill(dc, r, c.bg);
        Fill(dc, r, selected ? BlendColor(c.surface, accent, over ? 85 : 55) :
                    over ? c.hover : c.surface, Px(11));
        Label(dc, r, std::to_wstring(level), Px(14), selected ? accent : c.muted, selected, DT_CENTER);
        if (selected) Glyph(dc, {Px(4),r.bottom/2-Px(6),Px(16),r.bottom/2+Px(6)}, Icon::Check, accent);
        return;
    }
    if (id == Undo)
    {
        Fill(dc, r, c.surface);
        if (d.hwndItem == hovered || (d.itemState & (ODS_FOCUS | ODS_SELECTED)))
            Fill(dc, r, c.active, Px(11));
        Glyph(dc, Box(5, 6, 16, 16), Icon::Undo, c.mint);
        r.left += Px(22);
        Label(dc, r, L"撤回", Px(13), c.mint, true, DT_CENTER);
        return;
    }
    const bool full = GetParent(d.hwndItem) == alert;
    const float factor = full ? alertScale : scale;
    const bool checked = (id >= DayBefore && id <= HourBefore &&
        Contains(id <= HalfDayBefore ? ordinary : urgent, quick[id - DayBefore])) ||
        (id >= Choice && id - Choice < choices.size() && Contains(selection, choices[id - Choice]));
    const bool primary = id == SaveTask || id == Import || id == ApplyOffsets ||
                         id == Acknowledge || id == NewTask;
    const bool quiet = id == Archive || id == Tomorrow || id == Remove;
    const bool focus = (d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT);
    const bool over = d.hwndItem == hovered;
    Fill(dc, r, c.bg);
    auto fill = primary ? c.mint : checked ? c.active : id == Batch ? c.purple : quiet ? c.bg : c.surface;
    auto color = primary ? c.onMint : checked || id == Tomorrow ? c.mint : id == Batch ? c.lilac :
                 id == Remove ? c.red : quiet || id == Close || id == Zoom ? c.muted : c.text;
    if (over || focus) fill = BlendColor(fill, c.text, 18);
    if (d.itemState & ODS_SELECTED) fill = BlendColor(fill, c.text, 30);
    if (d.itemState & ODS_DISABLED) fill = BlendColor(fill, c.bg, 135);
    Fill(dc, r, fill, static_cast<int>((primary || id == Batch || id == Finish ? 22 : 13) * factor));
    wchar_t caption[96]{};
    GetWindowTextW(d.hwndItem, caption, 96);
    const int cx = r.right / 2, cy = r.bottom / 2;
    if (id == Back || id == Close || id == Zoom)
    {
        const auto icon = id == Zoom ? (IsZoomed(panel) ? Icon::Restore : Icon::Maximize) :
                          id == Back && !job ? Icon::Back : Icon::Close;
        Glyph(dc, {cx-Px(9),cy-Px(9),cx+Px(9),cy+Px(9)}, icon, color);
        return;
    }
    if (id == NewTask || id == Batch || id == Image)
    {
        const int left = cx - Px(id == NewTask ? 29 : 43);
        Glyph(dc, {left,cy-Px(9),left+Px(18),cy+Px(9)},
              id == NewTask ? Icon::Plus : id == Batch ? Icon::Sparkle : Icon::Picture, color);
        r.left += Px(22);
    }
    if (checked)
    {
        Glyph(dc, {Px(7),cy-Px(7),Px(21),cy+Px(7)}, Icon::Check, color);
        r.left += Px(16);
    }
    if (id == Full || id == Notice)
    {
        Glyph(dc, {r.right-Px(22),cy-Px(7),r.right-Px(8),cy+Px(7)}, Icon::Next, c.muted);
        r.right -= Px(13);
    }
    const int size = full ? 16 : id >= Choice && wcslen(caption) > 7 ? 10 :
                     primary || id == Batch ? 15 : 13;
    Label(dc, r, caption, static_cast<int>(size * factor), color, primary || id == Batch, DT_CENTER);
}

// Paint the visible controls at their final positions before exposing the
// background. Do not consume pending input paints (caret, IME, selection).
void PaintFrame(HDC dc, const RECT& dirty, bool validateChildren = false)
{
    // The home scrollbar lies entirely in the plain gutter.
    const auto track = CurrentBar().track;
    if (page == Page::Home && dirty.left >= track.left && dirty.right <= track.right &&
        dirty.top >= track.top && dirty.bottom <= track.bottom)
    {
        Fill(dc, dirty, Colors().bg);
        PaintScrollBar(dc);
        return;
    }
    PaintPanel(dc);
    PaintScrollBar(dc);
    for (HWND child = GetWindow(panel, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
    {
        if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT r{}, clipped{};
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, panel, reinterpret_cast<POINT*>(&r), 2);
        if (!IntersectRect(&clipped, &r, &dirty)) continue;
        const int saved = SaveDC(dc);
        if (!saved) continue;
        IntersectClipRect(dc, clipped.left, clipped.top, clipped.right, clipped.bottom);
        OffsetViewportOrgEx(dc, r.left, r.top, nullptr);
        SendMessageW(child, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
        RestoreDC(dc, saved);
        const int id = GetDlgCtrlID(child);
        if (validateChildren && id != Title && id != Source && EqualRect(&clipped, &r))
            ValidateRect(child, nullptr);
    }
}

void Navigate(Page target)
{
    dragOffset = -1;
    scrollHot = false;
    wheelRemainder = 0;
    if (GetCapture() == panel) ReleaseCapture();
    picker::Close();
    page = target;
    // Batch visibility, too. ShowWindow on each field exposes the previous
    // page one control at a time and may synchronously repaint its siblings.
    HDWP batch = BeginDeferWindowPos(32);
    std::vector<std::pair<HWND, UINT>> changes;
    for (HWND child = GetWindow(panel, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
    {
        const int id = GetDlgCtrlID(child);
        bool visible = false;
        switch (page)
        {
        case Page::Home: visible = id == List || id == NewTask || id == Batch || id == Archive || id == SortPicker; break;
        case Page::Edit:
            visible = id == Back || (id >= LevelFirst && id <= LevelLast) || (id >= Title && id <= SaveTask) ||
                (editing >= 0 && (id == Complete || id == Remove)) ||
                (id >= Hour && id <= HourBefore);
            break;
        case Page::Smart: visible = id == Back || id == Source || id == Image || id == Import; break;
        case Page::Offsets: visible = id == Back || id >= Days; break;
        }
        visible = visible || id == Close || id == Zoom;
        if (visible == !!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                           SWP_NOREDRAW | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        changes.emplace_back(child, flags);
        if (batch) batch = DeferWindowPos(batch, child, nullptr, 0, 0, 0, 0, flags);
    }
    if (!batch || !EndDeferWindowPos(batch))
        for (auto [child, flags] : changes)
            SetWindowPos(child, nullptr, 0, 0, 0, 0, flags);
    Arrange();
    Status();
}

void Home(bool completed = false, const std::wstring& message = {})
{
    editing = -1;
    if (archive != completed) SendMessageW(Item(List), LB_SETTOPINDEX, 0, 0);
    archive = completed;
    Set(Archive, archive ? L"返回待办" : L"已完成");
    Navigate(Page::Home);
    RefreshList();
    Status(message);
    SetFocus(Item(NewTask));
}

void SelectDue(Time due)
{
    const auto stamp = LocalTime(due ? due : Now() + 86400);
    SYSTEMTIME date{};
    swscanf_s(stamp.c_str(), L"%4hu-%2hu-%2hu %2hu:%2hu", &date.wYear, &date.wMonth,
              &date.wDay, &date.wHour, &date.wMinute);
    DateTime_SetSystemtime(Item(Due), GDT_VALID, &date);
    SendMessageW(Item(Hour), CB_SETCURSEL, due ? date.wHour : 23, 0);
    SendMessageW(Item(Minute), CB_SETCURSEL, due ? date.wMinute : 59, 0);
}

int Selected(int id) { return static_cast<int>(SendMessageW(Item(id), CB_GETCURSEL, 0, 0)); }

Time SelectedDue()
{
    SYSTEMTIME d{};
    if (DateTime_GetSystemtime(Item(Due), &d) != GDT_VALID) return 0;
    wchar_t text[32]{};
    swprintf_s(text, L"%04d-%02d-%02d %02d:%02d", d.wYear, d.wMonth, d.wDay,
               Selected(Hour), Selected(Minute));
    return ParseTime(text);
}

void UpdateQuickButtons()
{
    for (int id : {Notice, Full})
    {
        const auto& offsets = id == Notice ? ordinary : urgent;
        const int start = id == Notice ? 0 : 2;
        std::wstring other;
        int count = 0;
        for (int value : offsets)
        {
            if (value == quick[start] || value == quick[start + 1]) continue;
            if (!count++) other = OffsetLabel(value);
        }
        if (count > 1) other += L" 等 " + std::to_wstring(count) + L" 项";
        Set(id, count ? other : L"其他时间");
    }
    for (int i = DayBefore; i <= HourBefore; ++i) InvalidateRect(Item(i), nullptr, FALSE);
}

void Editor(int index)
{
    editing = index;
    const Task blank;
    const Task& t = index < 0 ? blank : tasks[index];
    editPriority = t.priority;
    Set(Title, t.title);
    SelectDue(t.due);
    ordinary = t.notice;
    urgent = t.fullscreen;
    UpdateQuickButtons();
    Set(Complete, t.done ? L"恢复待办" : L"标为完成");
    Set(SaveTask, index < 0 ? L"添加待办" : L"保存修改");
    Navigate(Page::Edit);
    SetFocus(Item(Title));
}

void ShowBatch()
{
    editing = -1;
    Navigate(Page::Smart);
    SetFocus(Item(Source));
}

bool Commit(std::vector<Task> updated)
{
    if (!readable || !Save(path, updated))
    {
        if (panel) Status(L"保存失败，请检查目录权限、磁盘空间或任务数量（上限 1000）", true);
        return false;
    }
    tasks.swap(updated);
    nextEvent = 0;
    return true;
}

void Remember(Change change)
{
    if (history.size() >= 20) history.pop_front();
    history.push_back(std::move(change));
}

void ChangeTask(int index, bool remove)
{
    if (alert || index < 0 || index >= static_cast<int>(tasks.size())) return;
    Change change{index, remove, tasks[index]};
    if (remove)
    {
        const auto& task = change.before;
        if (!panelui::Prompt(panel, L"删除这条待办？",
            task.title + L"\n" + DisplayDue(task.due) + L"\n\n关联提醒也会删除。可在列表中撤回。",
            L"删除", Icon::Trash, true)) return;
        // The modal dialog pumps messages, including the reminder timer.
        if (!panel || alert || index >= static_cast<int>(tasks.size()) ||
            tasks[index].done != task.done) return;
        change.before = tasks[index];
    }
    auto updated = tasks;
    if (remove) updated.erase(updated.begin() + index);
    else updated[index].done = !updated[index].done;
    if (!Commit(std::move(updated))) return;
    Remember(std::move(change));
    Home(remove && archive);
}

void UndoChange()
{
    if (alert || page != Page::Home || history.empty()) return;
    const auto& change = history.back();
    const bool completed = change.before.done;
    const int index = change.index;
    auto updated = tasks;
    if (change.deleted)
        updated.insert(updated.begin() + index, change.before);
    else
        updated[index].done = completed; // keep later edits and delivered reminders
    if (!Commit(std::move(updated))) return;
    history.pop_back();
    Home(completed, history.empty() ? L"已撤回" : L"");
    HWND list = Item(List);
    const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (int row = 0; row < count; ++row)
    {
        if (SendMessageW(list, LB_GETITEMDATA, row, 0) != index) continue;
        RECT rect{};
        SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect));
        RECT viewport{};
        GetClientRect(list, &viewport);
        if (rect.top < 0 || rect.bottom > viewport.bottom)
            SendMessageW(list, LB_SETTOPINDEX, row, 0);
        break;
    }
}

RowHit HitRow(HWND list, LPARAM point)
{
    const auto hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, point);
    if (HIWORD(hit)) return {};
    const int row = LOWORD(hit);
    RECT r{};
    if (SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&r)) == LB_ERR)
        return {};
    InflateRect(&r, 0, -Px(4));
    POINT pt{GET_X_LPARAM(point), GET_Y_LPARAM(point)};
    if (!PtInRect(&r, pt)) return {};
    const int index = static_cast<int>(SendMessageW(list, LB_GETITEMDATA, row, 0));
    if (index < 0 || index >= static_cast<int>(tasks.size())) return {};
    return {index, pt.x < r.left + Px(actionWidth) ? Area::Check :
                   pt.x >= r.right - Px(actionWidth) ? Area::Delete : Area::Body, row};
}

void UpdateHotRow(HWND list, RowHit hit)
{
    if (hit.index == hotRow.index && hit.area == hotRow.area) return;
    for (int row : {hotRow.row, hit.row})
    {
        RECT r{};
        if (row >= 0 && SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&r)) != LB_ERR)
            InvalidateRect(list, &r, FALSE);
    }
    hotRow = hit;
}

LRESULT CALLBACK ListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    switch (msg)
    {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintField(hwnd); return 0;
    case WM_PRINTCLIENT:
    {
        auto dc = reinterpret_cast<HDC>(wp);
        RECT r{};
        GetClientRect(hwnd, &r);
        Fill(dc, r, Colors().bg);
        return DefSubclassProc(hwnd, msg, wp, PRF_CLIENT);
    }
    case WM_MOUSEMOVE:
    {
        const auto hit = HitRow(hwnd, lp);
        if (hit.index != hotRow.index || hit.area != hotRow.area)
        {
            UpdateHotRow(hwnd, hit);
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
        }
        if (hit.index >= 0) SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return 0;
    }
    case WM_MOUSEWHEEL: ScrollWheel(wp); return 0;
    case LB_SETTOPINDEX:
    case WM_VSCROLL:
    {
        UpdateHotRow(hwnd, {});
        const auto result = DefSubclassProc(hwnd, msg, wp, lp);
        const auto bar = CurrentBar();
        InvalidateRect(panel, &bar.track, FALSE);
        return result;
    }
    case WM_MOUSELEAVE:
        UpdateHotRow(hwnd, {});
        break;
    case WM_LBUTTONDOWN:
        pressedRow = HitRow(hwnd, lp);
        if (pressedRow.index >= 0) SetCapture(hwnd);
        return 0;
    case WM_LBUTTONDBLCLK: return 0;
    case WM_CAPTURECHANGED: pressedRow = {}; break;
    case WM_LBUTTONUP:
    {
        const auto press = pressedRow;
        const auto hit = HitRow(hwnd, lp);
        pressedRow = {};
        if (GetCapture() == hwnd) ReleaseCapture();
        if (alert || press.index < 0 || press.index != hit.index || press.area != hit.area) return 0;
        if (hit.area == Area::Body) Editor(hit.index);
        else ChangeTask(hit.index, hit.area == Area::Delete);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_DELETE || wp == VK_SPACE || wp == VK_RETURN)
        {
            const auto row = SendMessageW(hwnd, LB_GETCURSEL, 0, 0);
            if (row == LB_ERR || alert) return 0;
            const int index = static_cast<int>(SendMessageW(hwnd, LB_GETITEMDATA, row, 0));
            if (wp == VK_RETURN) Editor(index);
            else ChangeTask(index, wp == VK_DELETE);
            return 0;
        }
        const auto first = SendMessageW(hwnd, LB_GETTOPINDEX, 0, 0);
        const auto result = DefSubclassProc(hwnd, msg, wp, lp);
        const auto bar = CurrentBar();
        if (bar.first != first) InvalidateRect(panel, &bar.track, FALSE);
        return result;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void SaveEditor()
{
    Task t;
    t.title = Text(Title);
    t.priority = editPriority;
    t.due = SelectedDue();
    // The editor only exposes minutes. Preserve a countdown's seconds
    // when editing the title or reminder settings without changing its time.
    if (editing >= 0 && LocalTime(t.due) == LocalTime(tasks[editing].due))
        t.due = tasks[editing].due;
    if (t.title.empty()) return Status(L"请填写事项标题", true);
    if (!t.due || (t.due <= Now() && (editing < 0 || t.due != tasks[editing].due)))
        return Status(L"请选择未来的截止日期和时间", true);
    t.notice = ordinary;
    t.fullscreen = urgent;
    if (!ValidTask(t)) return Status(L"请至少选择一个提醒时间", true);
    if (editing >= 0)
    {
        const auto& old = tasks[editing];
        t.done = old.done;
        if (old.due == t.due && old.notice == t.notice && old.fullscreen == t.fullscreen)
            t.delivered = old.delivered;
        else Arm(t, Now());
    }
    else Arm(t, Now());
    auto updated = tasks;
    if (editing < 0) updated.push_back(t);
    else updated[editing] = t;
    if (Commit(std::move(updated))) Home(t.done, L"已保存");
}

void ImportRows(const std::wstring& input, Time reference)
{
    std::vector<Task> rows;
    std::wstring error;
    if (!ParseRows(input, rows, error, reference)) return Status(L"有事项缺少有效的日期或标题，请补充后再确认", true);
    const auto now = Now();
    auto updated = tasks;
    for (auto& row : rows)
    {
        if (row.due <= now) return Status(L"请检查已过期的事项：" + row.title, true);
        if (std::any_of(updated.begin(), updated.end(), [&](const Task& item) {
            return !item.done && item.due == row.due && item.title == row.title;
        })) continue;
        Arm(row, now);
        updated.push_back(std::move(row));
    }
    const auto count = updated.size() - tasks.size();
    if (!count) return Status(L"这些事项已在待办列表中", true);
    if (Commit(std::move(updated)))
    {
        Set(Source, L"");
        std::string().swap(attachment);
        Set(Image, L"添加图片");
        Home(false, L"已添加 " + std::to_wstring(count) + L" 项待办");
    }
}

void Attach(bool paste)
{
    if (job) return;
    bool ok = false;
    if (paste)
    {
        if (!OpenClipboard(panel)) return Status(L"无法打开剪贴板，请再试一次", true);
        const auto bmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (bmp) ok = PrepareImage({}, bmp, attachment);
        CloseClipboard();
    }
    else if (!attachment.empty())
    {
        std::string().swap(attachment);
        Set(Image, L"添加图片");
        return Status(L"图片已移除");
    }
    else
    {
        wchar_t file[MAX_PATH]{};
        OPENFILENAMEW pick{};
        pick.lStructSize = sizeof(pick);
        pick.hwndOwner = panel;
        pick.lpstrFile = file;
        pick.nMaxFile = MAX_PATH;
        pick.lpstrFilter = L"图片文件\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0\0";
        pick.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (!GetOpenFileNameW(&pick)) return;
        ok = PrepareImage(file, nullptr, attachment);
    }
    if (!ok) return Status(L"无法读取图片，请用 2400 万像素以内的 PNG 或 JPEG", true);
    Set(Image, L"移除图片");
    Status(L"已附加 1 张图片");
}

LRESULT CALLBACK InputProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_MOUSEWHEEL) { ScrollWheel(wp); return 0; }
    if (msg == WM_PASTE && IsClipboardFormatAvailable(CF_BITMAP) &&
        !IsClipboardFormatAvailable(CF_UNICODETEXT))
    {
        Attach(true);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void Busy(bool busy)
{
    SetTimer(panel, 1, busy ? 100 : 1000, nullptr);
    for (int id : {Image, Import}) EnableWindow(Item(id), !busy);
    SendMessageW(Item(Source), EM_SETREADONLY, busy, 0);
    Set(Back, busy ? L"取消" : L"返回");
    Set(Import, busy ? L"整理中…" : L"确认");
}

HWND Child(int id, const wchar_t* name, int limit = 0);

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    const auto c = Colors();
    const int id = GetDlgCtrlID(hwnd);
    const bool calendar = id == Due;
    const bool toggle = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK ||
        (msg == WM_KEYDOWN && (wp == VK_F4 || wp == VK_SPACE || wp == VK_RETURN)) ||
        (msg == WM_SYSKEYDOWN && (wp == VK_DOWN || wp == VK_UP));
    if (toggle || (!calendar && msg == CB_SHOWDROPDOWN))
    {
        if (toggle ? picker::Active(hwnd) : !wp) picker::Close();
        else
        {
            SetFocus(hwnd);
            picker::Open(hwnd, calendar, scale);
        }
        return TRUE;
    }
    if (!calendar && msg == CB_GETDROPPEDSTATE) return picker::Active(hwnd);
    if (msg == WM_LBUTTONUP || (msg == WM_CHAR && (wp == VK_SPACE || wp == VK_RETURN))) return 0;
    if ((msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_NCDESTROY) &&
        picker::Active(hwnd)) picker::Close();
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) { PaintField(hwnd); return 0; }
    if (msg == WM_PRINTCLIENT)
    {
        HDC dc = reinterpret_cast<HDC>(wp);
        RECT box{};
        GetClientRect(hwnd, &box);
        Fill(dc, box, c.bg);
        const bool expanded = picker::Active(hwnd);
        Fill(dc, box, expanded ? c.active : GetFocus() == hwnd ? c.hover : c.surface, Px(12));
        const int cy = box.bottom / 2;
        Glyph(dc, {box.right-Px(22),cy-Px(7),box.right-Px(8),cy+Px(7)}, Icon::Down, expanded ? c.mint : c.muted);
        if (id == Due)
        {
            Glyph(dc, {Px(12),cy-Px(9),Px(30),cy+Px(9)}, Icon::Calendar, c.mint);
            box.left += Px(28);
        }
        box.left += Px(6);
        box.right -= Px(22);
        Label(dc, box, Text(id), Px(id == SortPicker ? 12 : 14), c.text, false, DT_CENTER);
        return 0;
    }
    const auto result = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == CB_SETCURSEL ||
        msg == DTM_SETSYSTEMTIME || msg == WM_KEYDOWN || msg == WM_LBUTTONUP)
        InvalidateRect(hwnd, nullptr, FALSE);
    return result;
}

HWND CreatePicker(int id)
{
    HWND box = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        0, 0, Px(100), Px(234), panel,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SetWindowSubclass(box, PickerProc, 1, 0);
    SendMessageW(box, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    return box;
}

void NumberPicker(int id, int max, const wchar_t* unit)
{
    HWND box = CreatePicker(id);
    for (int i = 0; i <= max; ++i)
    {
        const auto label = std::to_wstring(i) + L" " + unit;
        SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
}

void RenderChoices()
{
    for (int i = 0; i < static_cast<int>(choices.size()); ++i)
        if (Item(Choice + i)) DestroyWindow(Item(Choice + i));
    choices.assign(std::begin(presets), std::end(presets));
    for (int value : selection)
        if (!Contains(choices, value)) choices.push_back(value);
    for (int i = 0; i < static_cast<int>(choices.size()); ++i)
        Child(Choice + i, OffsetLabel(choices[i]).c_str());
    if (page == Page::Offsets) Arrange();
}

void PickOffsets(int id)
{
    picking = id;
    selection = id == Notice ? ordinary : urgent;
    if (!Item(Days))
    {
        NumberPicker(Days, 365, L"天");
        NumberPicker(Hours, 23, L"小时");
        NumberPicker(Minutes, 59, L"分钟");
        Child(AddOffset, L"加入");
        Child(ApplyOffsets, L"确定");
    }
    for (int field : {Days, Hours, Minutes}) SendMessageW(Item(field), CB_SETCURSEL, 0, 0);
    RenderChoices();
    Navigate(Page::Offsets);
    SetFocus(Item(Choice));
}

void FinishPicking(bool apply)
{
    if (apply)
    {
        (picking == Notice ? ordinary : urgent) = selection;
        UpdateQuickButtons();
    }
    Navigate(Page::Edit);
    SetFocus(Item(picking));
}

bool Toggle(std::vector<int>& offsets, int value)
{
    auto it = std::find(offsets.begin(), offsets.end(), value);
    if (it != offsets.end()) offsets.erase(it);
    else
    {
        if (value < 0 || value > 525600 || offsets.size() >= 16)
        {
            Status(L"每类最多 16 个提醒，最多提前 365 天", true);
            return false;
        }
        offsets.push_back(value);
        std::sort(offsets.rbegin(), offsets.rend());
    }
    Status();
    return true;
}

void GoBack()
{
    if (page == Page::Offsets) return FinishPicking(false);
    if (page == Page::Smart)
    {
        job.reset();
        Busy(false);
        Set(Source, L"");
        std::string().swap(attachment);
        Set(Image, L"添加图片");
    }
    Home(archive);
}

void StartExtract()
{
    if (job) return;
    static std::weak_ptr<Extraction> outstanding;
    if (!outstanding.expired()) return Status(L"上一条请求仍在处理，请稍后再试", true);
    const auto text = Text(Source);
    if (text.empty() && attachment.empty()) return Status(L"请先输入文字或粘贴图片", true);
    const bool ai = !g_settings.ddlApiBase.empty();
    AiApiSettings settings{g_settings.ddlApiBase, g_settings.ddlApiKey, {}, g_settings.ddlModel};
    Busy(true);
    job = ExtractAsync(text, attachment, ai, std::move(settings));
    outstanding = job;
    Status(ai ? L"AI 正在整理，请稍候…" : L"正在本机提取…");
}

void PollJob()
{
    if (!job || !job->ready.load()) return;
    auto result = std::move(job);
    Busy(false);
    if (!result->error.empty())
    {
        if (!result->recognized.empty())
        {
            Set(Source, Text(Source) + L"\r\n" + result->recognized);
            Attach(false);
        }
        return Status(result->error, true);
    }
    ImportRows(result->rows, result->reference);
}

void Action(int id, int code)
{
    if (alert) return;
    if (id == Source && (code == EN_CHANGE || code == EN_VSCROLL))
    {
        const auto bar = CurrentBar();
        InvalidateRect(panel, &bar.track, FALSE);
        return;
    }
    if (code == CBN_SELCHANGE && id == SortPicker)
    {
        const int mode = Selected(id);
        if (mode >= 0 && mode <= static_cast<int>(SortMode::Remaining))
        {
            sortMode = static_cast<SortMode>(mode);
            SendMessageW(Item(List), LB_SETTOPINDEX, 0, 0);
            RefreshList();
        }
        InvalidateRect(Item(id), nullptr, FALSE);
        return;
    }
    if (code == CBN_SELCHANGE && (id == Hour || id == Minute || (id >= Days && id <= Minutes)))
    {
        InvalidateRect(Item(id), nullptr, FALSE);
        return;
    }
    if (code != BN_CLICKED) return;
    if (id >= LevelFirst && id <= LevelLast)
    {
        InvalidateRect(Item(LevelFirst + editPriority), nullptr, FALSE);
        editPriority = id - LevelFirst;
        InvalidateRect(Item(id), nullptr, FALSE);
        return;
    }
    if (id >= Choice && id - Choice < static_cast<int>(choices.size()))
    {
        Toggle(selection, choices[id - Choice]);
        InvalidateRect(Item(id), nullptr, FALSE);
        return;
    }
    if (id >= DayBefore && id <= HourBefore)
    {
        Toggle(id <= HalfDayBefore ? ordinary : urgent, quick[id - DayBefore]);
        UpdateQuickButtons();
        return;
    }
    switch (id)
    {
    case Zoom: ShowWindow(panel, IsZoomed(panel) ? SW_RESTORE : SW_MAXIMIZE); break;
    case Close: SendMessageW(panel, WM_CLOSE, 0, 0); break;
    case Back: GoBack(); break;
    case Archive: Home(!archive); break;
    case NewTask: Editor(-1); break;
    case Batch: ShowBatch(); break;
    case Tomorrow: SelectDue(0); break;
    case Notice:
    case Full: PickOffsets(id); break;
    case AddOffset:
    {
        const int value = Selected(Days) * 1440 + Selected(Hours) * 60 + Selected(Minutes);
        if (Contains(selection, value)) return Status(L"这个时间已选中");
        if (Toggle(selection, value))
        {
            RenderChoices();
            Status(L"已选中 " + OffsetLabel(value));
        }
        break;
    }
    case ApplyOffsets: FinishPicking(true); break;
    case SaveTask: SaveEditor(); break;
    case Complete:
    case Remove: ChangeTask(editing, id == Remove); break;
    case Undo: UndoChange(); break;
    case Image: Attach(false); break;
    case Import: StartExtract(); break;
    }
}

LRESULT CALLBACK HoverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEMOVE && hovered != hwnd)
    {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
        hovered = hwnd;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if ((msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) && hovered == hwnd)
    {
        hovered = nullptr;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_SETCURSOR)
    {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

HWND Child(int id, const wchar_t* name, int limit)
{
    const bool list = id == List;
    const bool multi = id == Source;
    const DWORD style = WS_CHILD | WS_TABSTOP |
        (list ? LBS_OWNERDRAWFIXED | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT :
         limit ? (multi ? ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL :
                    ES_AUTOHSCROLL) : BS_OWNERDRAW);
    auto wnd = CreateWindowExW(0, list ? L"LISTBOX" : limit ? L"EDIT" : L"BUTTON", name,
        style, 0, 0, 0, 0, panel, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(wnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    if (!limit && !list) SetWindowSubclass(wnd, HoverProc, 2, 0);
    if (id >= Choice && page == Page::Offsets) ShowWindow(wnd, SW_SHOWNA);
    if (limit)
    {
        SendMessageW(wnd, EM_SETLIMITTEXT, limit, 0);
        SendMessageW(wnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Px(9), Px(9)));
    }
    return wnd;
}

void CreateControls()
{
    font = MakeFont(Px(14), false);
    HDC dc = GetDC(panel);
    TEXTMETRICW metrics{};
    const auto old = SelectObject(dc, font);
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old);
    ReleaseDC(panel, dc);
    textLineHeight = std::max<LONG>(1, metrics.tmHeight);
    HWND list = Child(List, L"");
    SendMessageW(list, LB_SETITEMHEIGHT, 0, Px(rowHeight));
    SetWindowSubclass(list, ListProc, 1, 0);
    Child(Undo, L"撤回");
    Child(NewTask, L"新建");
    Child(Batch, L"智能整理");
    HWND sort = CreatePicker(SortPicker);
    for (const auto name : {L"综合排序", L"优先级", L"截止时间", L"剩余时间"})
        SendMessageW(sort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    SendMessageW(sort, CB_SETCURSEL, static_cast<int>(sortMode), 0);
    Child(Archive, L"已完成");
    Child(Back, L"返回");
    Child(Zoom, L"最大化");
    Child(Close, L"关闭");
    Child(Title, L"", 150);
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_DATE_CLASSES};
    InitCommonControlsEx(&common);
    HWND date = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"", WS_CHILD | WS_TABSTOP | DTS_SHORTDATEFORMAT,
        Px(24), Px(193), Px(184), Px(40), panel, reinterpret_cast<HMENU>(Due),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(date, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    SetWindowLongPtrW(date, GWL_EXSTYLE, GetWindowLongPtrW(date, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE);
    SetWindowPos(date, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
    DateTime_SetFormat(date, L"yyyy-MM-dd");
    SetWindowSubclass(date, PickerProc, 1, 0);
    NumberPicker(Hour, 23, L"时");
    NumberPicker(Minute, 59, L"分");
    Child(Tomorrow, L"明天 23:59");
    for (int i = 0; i <= 5; ++i)
        Child(LevelFirst + i, (L"优先级 " + std::to_wstring(i)).c_str());
    for (int i = 0; i < 4; ++i)
        Child(DayBefore + i, OffsetLabel(quick[i]).c_str());
    Child(Notice, L"");
    Child(Full, L"");
    Child(SaveTask, L"");
    Child(Complete, L"");
    Child(Remove, L"删除");
    auto source = Child(Source, L"", 12000);
    SetWindowSubclass(source, InputProc, 1, 0);
    Child(Image, L"添加图片");
    Child(Import, L"确认");
    SetTimer(panel, 1, 1000, nullptr);
    Home();
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_NCCALCSIZE: return 0; // keep the native resize loop, draw our own frame
    case WM_GETMINMAXINFO:
    {
        auto& bounds = *reinterpret_cast<MINMAXINFO*>(lp);
        bounds.ptMinTrackSize = {Px(width), Px(height)};
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
        {
            const auto& work = mi.rcWork;
            bounds.ptMaxPosition = {work.left - mi.rcMonitor.left, work.top - mi.rcMonitor.top};
            bounds.ptMaxSize = {work.right - work.left, work.bottom - work.top};
        }
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        picker::Close();
        break;
    case WM_SIZING:
        resizing = true;
        return TRUE;
    case WM_EXITSIZEMOVE:
        if (resizing)
        {
            resizing = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SIZE:
    {
        picker::Close();
        if (wp == SIZE_MINIMIZED || !panel || !Item(Zoom)) return 0;
        const int w = LOWORD(lp), h = HIWORD(lp);
        viewWidth = std::max(width, static_cast<int>(std::lround(w / scale)));
        viewHeight = std::max(height, static_cast<int>(std::lround(h / scale)));
        const bool zoomed = IsZoomed(hwnd);
        if (!zoomed) { normalWidth = viewWidth; normalHeight = viewHeight; }
        if (!resizing) Set(Zoom, zoomed ? L"还原" : L"最大化");
        Arrange();
        return 0;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) { Action(Zoom, BN_CLICKED); return 0; }
        break;
    case WM_CREATE:
        panel = hwnd;
        CreateControls();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
    {
        RECT client{};
        GetClientRect(hwnd, &client);
        buffer.Paint(reinterpret_cast<HDC>(wp), client, [&](HDC frame) { PaintFrame(frame, client); });
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd, &ps);
        // A nonrectangular update can leave unpainted holes inside rcPaint.
        // Never validate a child behind such a hole.
        RECT clip{};
        const bool solid = GetClipBox(dc, &clip) == SIMPLEREGION && EqualRect(&clip, &ps.rcPaint);
        buffer.Paint(dc, ps.rcPaint, [&](HDC frame) { PaintFrame(frame, ps.rcPaint, solid); });
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM:
    {
        auto item = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (RectVisible(item.hDC, &item.rcItem))
            buffer.Paint(item.hDC, item.rcItem, [&](HDC dc) {
                item.hDC = dc;
                DrawControl(item);
            });
        return TRUE;
    }
    case WM_MOUSEWHEEL:
        if (page == Page::Home || page == Page::Smart) { ScrollWheel(wp); return 0; }
        break;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    {
        const auto bar = CurrentBar();
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const bool inside = bar.limit && PtInRect(&bar.track, pt);
        if (inside != scrollHot)
        {
            scrollHot = inside;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            if (inside) TrackMouseEvent(&track);
            InvalidateRect(hwnd, &bar.track, FALSE);
        }
        if (msg == WM_LBUTTONDOWN && inside)
        {
            dragOffset = pt.y >= bar.top && pt.y < bar.top + bar.thumb ? pt.y - bar.top : bar.thumb / 2;
            SetCapture(hwnd);
            InvalidateRect(hwnd, &bar.track, FALSE);
        }
        if (bar.limit && dragOffset >= 0)
            ScrollTo(bar, MulDiv(pt.y - bar.track.top - dragOffset, bar.limit, bar.travel));
        if (inside || dragOffset >= 0) SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return 0;
    }
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd && dragOffset >= 0) ReleaseCapture();
        break;
    case WM_MOUSELEAVE:
    case WM_CAPTURECHANGED:
    {
        if (msg == WM_MOUSELEAVE ? !scrollHot : dragOffset < 0) break;
        if (msg == WM_MOUSELEAVE) scrollHot = false;
        else dragOffset = -1;
        const auto bar = CurrentBar();
        InvalidateRect(hwnd, &bar.track, FALSE);
        break;
    }
    case WM_NCHITTEST:
    {
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ScreenToClient(hwnd, &pt);
        RECT r{};
        GetClientRect(hwnd, &r);
        if (!IsZoomed(hwnd))
        {
            const int border = Px(7), corner = Px(20);
            const bool left = pt.x < border, right = pt.x >= r.right - border;
            const bool top = pt.y < border, bottom = pt.y >= r.bottom - border;
            if (left || right || top || bottom)
            {
                if (pt.y < corner) return pt.x < corner ? HTTOPLEFT : pt.x >= r.right - corner ? HTTOPRIGHT : HTTOP;
                if (pt.y >= r.bottom - corner) return pt.x < corner ? HTBOTTOMLEFT : pt.x >= r.right - corner ? HTBOTTOMRIGHT : HTBOTTOM;
                return left ? HTLEFT : HTRIGHT;
            }
        }
        if (pt.y < Px(65) && ChildWindowFromPointEx(hwnd, pt, CWP_SKIPINVISIBLE) == hwnd)
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) picker::Close();
        break;
    case WM_MEASUREITEM:
        reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = Px(rowHeight);
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC:
    {
        const auto c = Colors();
        auto dc = reinterpret_cast<HDC>(wp);
        const bool list = reinterpret_cast<HWND>(lp) == Item(List);
        SetTextColor(dc, c.text);
        SetBkColor(dc, list ? c.bg : c.surface);
        SetDCBrushColor(dc, list ? c.bg : c.surface);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND: Action(LOWORD(wp), HIWORD(wp)); return 0;
    case WM_TIMER:
    {
        PollJob();
        if (clearStatusAt && GetTickCount64() >= clearStatusAt) Status();
        if (page == Page::Home && nextRanking && Now() >= nextRanking &&
            !resizing && !GetCapture() && !alert) RefreshList(true);
        if (page == Page::Home && !archive)
        {
            // Only repaint visible rows when their remaining-time label changes.
            const auto now = Now();
            static Time lastUpdate = 0;
            const auto elapsed = now - lastUpdate;
            lastUpdate = now;
            HWND list = Item(List);
            const auto first = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
            const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
            const auto limit = first + VisibleRows(list) + 1;
            for (auto row = first; row < count && row < limit; ++row)
            {
                const auto index = SendMessageW(list, LB_GETITEMDATA, row, 0);
                if (index == LB_ERR) continue;
                const auto left = tasks[index].due - now;
                if (Remaining(left) == Remaining(left + elapsed)) continue;
                RECT rect{};
                SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect));
                InvalidateRect(list, &rect, FALSE);
            }
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        picker::Close();
        KillTimer(hwnd, 1);
        resizing = false;
        job.reset();
        std::string().swap(attachment);
        panel = nullptr;
        editing = -1;
        break;
    case WM_NCDESTROY:
        buffer.Reset();
        DeleteObject(font);
        font = nullptr;
        hovered = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void PaintAlert(HDC dc, HWND hwnd)
{
    const auto c = Colors();
    if (active < 0) return;
    RECT screen{};
    GetClientRect(hwnd, &screen);
    // Draw directly to the display DC. No screen-sized DIB or wallpaper cache.
    Fill(dc, screen, c.bg);
    const auto& t = tasks[active];
    const int cy = screen.bottom / 2;
    const auto line = [&](const std::wstring& text, int y, int size, COLORREF color, bool bold) {
        int center = cy + static_cast<int>(y * alertScale);
        int px = static_cast<int>(size * alertScale);
        Label(dc, {40, center - px, screen.right - 40, center + px}, text, px, color, bold, DT_CENTER);
    };
    const int cx = screen.right / 2;
    auto px = [](int n) { return static_cast<int>(n * alertScale); };
    Fill(dc, {cx-px(33),cy-px(215),cx+px(33),cy-px(149)}, c.active, px(24));
    Glyph(dc, {cx-px(16),cy-px(198),cx+px(16),cy-px(166)}, Icon::Clock, c.mint);
    line(t.title, -90, 36, c.text, true);
    line(Remaining(t.due - Now()), -12, 42, c.mint, true);
    line(L"截止于  " + DisplayDue(t.due), 54, 17, c.muted, false);
    line(L"按 Esc 关闭本次提醒", 220, 13, c.muted, false);
}

void CloseAlert()
{
    if (alert) DestroyWindow(alert);
    active = -1;
}

void AcknowledgeAlert(bool done)
{
    if (active < 0) return;
    const int index = active;
    auto updated = tasks;
    auto& t = updated[index];
    t.delivered = std::max(t.delivered, Pending(t, Now()).at);
    t.done = done;
    const Task previous = tasks[index];
    bool saved = Commit(std::move(updated));
    if (saved && done) Remember({index, false, previous});
    CloseAlert();
    if (!saved)
    {
        nextEvent = Now() + 60;
        panelui::Prompt(owner, L"无法保存提醒状态", L"灵动岛将在一分钟后重试。", L"知道了", Icon::Bell);
    }
    if (panel)
    {
        RefreshList();
        if (page == Page::Home && saved && done) Status();
        if (editing == index) Set(Complete, tasks[index].done ? L"恢复待办" : L"标为完成");
    }
}

LRESULT CALLBACK AlertProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd, &ps);
        PaintAlert(dc, hwnd);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        DrawControl(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == Acknowledge || LOWORD(wp) == Finish)
            AcknowledgeAlert(LOWORD(wp) == Finish);
        return 0;
    case WM_CLOSE: AcknowledgeAlert(false); return 0;
    case WM_DISPLAYCHANGE:
        CloseAlert();
        nextEvent = 0;
        return 0;
    case WM_DESTROY: alert = nullptr; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool EnsureClass(const wchar_t* name, WNDPROC proc)
{
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    wc.lpfnWndProc = proc;
    if (proc == PanelProc) wc.style = CS_DBLCLKS;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

void OpenAlert(int index)
{
    picker::Close();
    if (!EnsureClass(alertClass, AlertProc)) return;
    const auto capsule = GetIslandRestingCapsuleRect();
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&capsule, MONITOR_DEFAULTTONEAREST), &info)) return;
    const auto& r = info.rcMonitor;
    const int w = r.right - r.left, h = r.bottom - r.top;
    alertScale = std::min({GetIslandDpi() / 96.f, w / 640.f, h / 540.f});
    active = index;
    alert = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, alertClass, L"DDL 截止提醒",
        WS_POPUP | WS_CLIPCHILDREN, r.left, r.top, w, h, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!alert) { active = -1; return; }
    for (int i = 0; i < 2; ++i)
        CreateWindowExW(0, L"BUTTON", i == 0 ? L"我知道了" : L"标为完成",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            w / 2 + static_cast<int>((i == 0 ? -178 : 8) * alertScale),
            h / 2 + static_cast<int>(135 * alertScale), static_cast<int>(170 * alertScale),
            static_cast<int>(50 * alertScale), alert,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(i == 0 ? Acknowledge : Finish)),
            GetModuleHandleW(nullptr), nullptr);
    ShowWindow(alert, SW_SHOW);
    SetForegroundWindow(alert);
    SetFocus(alert);
}
}

void Init(HWND hwnd, const std::wstring& testPath)
{
    owner = hwnd;
    path = testPath;
    if (path.empty())
    {
        wchar_t folder[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, folder)))
        {
            std::wstring directory = std::wstring(folder) + L"\\DynamicIsland";
            if (CreateDirectoryW(directory.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
                path = directory + L"\\deadlines.tsv";
        }
    }
    tasks.clear();
    history.clear();
    readable = Load(path, tasks);
    nextEvent = 0;
}

void Show()
{
    if (alert) { SetForegroundWindow(alert); return; }
    if (!panel)
    {
        if (!EnsureClass(panelClass, PanelProc)) return;
        const auto work = GetIslandWorkArea();
        const int w = work.right - work.left, h = work.bottom - work.top;
        scale = std::min({GetIslandDpi() / 96.f, (w - 32) / float(width), (h - 90) / float(height)});
        const DWORD style = WS_POPUP | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
        viewWidth = std::clamp(normalWidth, width, std::max(width, int((w - 32) / scale)));
        viewHeight = std::clamp(normalHeight, height, std::max(height, int((h - 32) / scale)));
        const int pw = Px(viewWidth), ph = Px(viewHeight);
        if (!CreateWindowExW(WS_EX_TOOLWINDOW, panelClass, L"灵动岛  ·  DDL 提醒",
            style, work.left + (w - pw) / 2, work.top + (h - ph) / 2, pw, ph,
            owner, nullptr, GetModuleHandleW(nullptr), nullptr)) return;
        panelui::ApplyFrame(panel);
    }
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    SetFocus(Item(page == Page::Home ? NewTask : page == Page::Smart ? Source :
                  page == Page::Offsets ? Choice : Title));
}

void RefreshTheme()
{
    if (panel)
    {
        panelui::ApplyFrame(panel);
        picker::Refresh();
        RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    if (alert) RedrawWindow(alert, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void Shutdown()
{
    CloseAlert();
    if (panel) DestroyWindow(panel);
    tasks.clear();
    history.clear();
    owner = nullptr;
}

bool FilterMessage(MSG& msg)
{
    if (picker::Filter(msg)) return true;
    HWND wnd = alert ? alert : panel;
    if (!wnd || (msg.hwnd != wnd && !IsChild(wnd, msg.hwnd))) return false;
    if (!alert && msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000))
    {
        const auto id = GetDlgCtrlID(msg.hwnd);
        if (page == Page::Home && msg.wParam == 'Z')
        {
            if (!(msg.lParam & (1L << 30))) UndoChange();
            return true;
        }
        if (id == Source && msg.wParam == 'V' && IsClipboardFormatAvailable(CF_BITMAP) &&
            !IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            Attach(true);
            return true;
        }
        if (msg.wParam == 'A' && (id == Title || id == Source))
        {
            SendMessageW(msg.hwnd, EM_SETSEL, 0, -1);
            return true;
        }
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
    {
        if (!alert && page != Page::Home) GoBack();
        else SendMessageW(wnd, WM_CLOSE, 0, 0);
        return true;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB)
    {
        SetFocus(GetNextDlgTabItem(wnd, msg.hwnd, (GetKeyState(VK_SHIFT) & 0x8000) != 0));
        return true;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && !alert)
    {
        const int id = GetDlgCtrlID(msg.hwnd);
        if (id == Source && (GetKeyState(VK_CONTROL) & 0x8000)) StartExtract();
        else if (id == Title) SaveEditor();
        else if (id == SortPicker || id == Hour || id == Minute || (id >= Days && id <= Minutes))
            SendMessageW(msg.hwnd, CB_SHOWDROPDOWN, TRUE, 0);
        else if (id == Due) SendMessageW(msg.hwnd, WM_KEYDOWN, VK_F4, 0);
        else if (id == List) SendMessageW(msg.hwnd, WM_KEYDOWN, VK_RETURN, 0);
        else if (id != Source && msg.hwnd != panel) SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
        else return false;
        return true;
    }
    return false;
}

bool AlertOpen() { return alert != nullptr; }

std::wstring Tick(bool game, bool toastAvailable)
{
    if (tasks.empty()) return {};
    if (game)
    {
        // Leave the delivery cursor untouched, including when the game starts
        // while an unacknowledged alert is already on screen.
        if (alert) CloseAlert();
        return {};
    }
    const Time now = Now();
    if (alert)
    {
        static Time minute = 0;
        if (now / 60 != minute)
        {
            minute = now / 60;
            InvalidateRect(alert, nullptr, FALSE);
        }
        return {};
    }
    if (now < nextEvent) return {};
    nextEvent = (std::numeric_limits<Time>::max)();
    int candidate = -1;
    Event chosen{};
    for (size_t i = 0; i < tasks.size(); ++i)
    {
        const auto& task = tasks[i];
        if (task.done) continue;
        for (const auto* offsets : {&task.notice, &task.fullscreen})
            for (const int minutes : *offsets)
            {
                const Time at = task.due - minutes * 60LL;
                if (at > task.delivered) nextEvent = std::min(nextEvent, at);
            }
        const auto e = Pending(task, now);
        if (e.at && (candidate < 0 || (e.fullscreen && !chosen.fullscreen) ||
            (e.fullscreen == chosen.fullscreen && task.due < tasks[candidate].due)))
        {
            candidate = static_cast<int>(i);
            chosen = e;
        }
    }
    if (candidate < 0) return {};
    if (chosen.fullscreen)
    {
        OpenAlert(candidate);
        if (!alert) nextEvent = now + 2;
        return {};
    }
    if (!toastAvailable) { nextEvent = now + 1; return {}; }
    auto updated = tasks;
    updated[candidate].delivered = chosen.at;
    if (!Commit(std::move(updated))) nextEvent = now + 60;
    const auto& t = tasks[candidate];
    return L"DDL  ·  " + Remaining(t.due - now) + L"  " + t.title.substr(0, 28);
}
}
