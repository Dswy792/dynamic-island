#include "deadlines.h"
#include "deadline_input.h"
#include "app_state.h"
#include "layout.h"
#include "color_util.h"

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
    List = 100, NewTask, Batch, Title, Due, Tomorrow, Notice, Full, SaveTask,
    Complete, Remove, Source, Image, Back, Archive, Import,
    Acknowledge, Finish, Hour, Minute, DayBefore, HalfDayBefore, TwoHoursBefore, HourBefore,
    Days, Hours, Minutes, AddOffset, ApplyOffsets, Close, Choice
};

HWND owner = nullptr, panel = nullptr, alert = nullptr, hovered = nullptr;
std::vector<Task> tasks;
std::wstring path;
bool readable = true;
int editing = -1, active = -1;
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

namespace ink
{
constexpr COLORREF bg = RGB(19,20,23), surface = RGB(33,35,40), hover = RGB(45,48,54);
constexpr COLORREF text = RGB(245,246,249), muted = RGB(161,166,178);
constexpr COLORREF mint = RGB(155,234,205), onMint = RGB(14,46,38), active = RGB(36,65,56);
constexpr COLORREF lilac = RGB(204,190,255), purple = RGB(49,43,67);
constexpr COLORREF peach = RGB(255,183,143), red = RGB(255,153,150);
}

void Fill(HDC dc, RECT r, COLORREF color, int radius = 0)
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

enum class Icon { Calendar, Clock, Bell, Screen, Sparkle, Picture, Plus, Back, Close, Check, Down, Next };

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
    case Icon::Close: draw({{5,5},{19,19}}); draw({{5,19},{19,5}}); break;
    case Icon::Check: draw({{4,12},{10,18},{20,6}}); break;
    case Icon::Down: draw({{6,9},{12,15},{18,9}}); break;
    case Icon::Next: draw({{9,5},{16,12},{9,19}}); break;
    }
}

HFONT MakeFont(int pixels, bool bold)
{
    return CreateFontW(-pixels, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
}

void Label(HDC dc, RECT r, const std::wstring& text, int pixels, COLORREF color,
           bool bold = false, UINT align = DT_LEFT)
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

void Status(const std::wstring& s = {}, bool error = false)
{
    status = s;
    warning = error;
    InvalidateRect(panel, nullptr, FALSE);
}

void RefreshList()
{
    if (!panel || page != Page::Home) return;
    HWND list = Item(List);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    std::vector<int> order;
    for (int i = 0; i < static_cast<int>(tasks.size()); ++i)
        if (tasks[i].done == archive) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) {
        return tasks[a].due < tasks[b].due;
    });
    for (int i : order) SendMessageW(list, LB_ADDSTRING, 0, i);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    ShowWindow(list, order.empty() ? SW_HIDE : SW_SHOWNA);
    InvalidateRect(list, nullptr, TRUE);
    InvalidateRect(panel, nullptr, FALSE);
}

void PaintPanel(HDC dc)
{
    using namespace ink;
    Fill(dc, Box(0, 0, width, height), bg);
    const bool home = page == Page::Home;
    const auto title = home ? (archive ? L"已完成" : L"我的待办") :
        page == Page::Smart ? L"智能整理" : page == Page::Offsets ?
        (picking == Notice ? L"普通提醒" : L"全屏提醒") :
        editing < 0 ? L"新建待办" : L"编辑待办";
    Label(dc, Box(68, 18, 220, 38), title, Px(20), text, true);
    if (home)
    {
        Fill(dc, Box(24, 20, 34, 34), ink::active, Px(12));
        Glyph(dc, Box(31, 27, 20, 20), Icon::Calendar, mint);
        const auto count = SendMessageW(Item(List), LB_GETCOUNT, 0, 0);
        if (count)
        {
            RECT badge = Box(archive ? 140 : 161, 25, 43, 24);
            Fill(dc, badge, surface, Px(12));
            Label(dc, badge, std::to_wstring(count), Px(12), muted, true, DT_CENTER);
        }
        else
        {
            Fill(dc, Box(188, 152, 72, 72), ink::active, Px(26));
            Glyph(dc, Box(206, 170, 36, 36), Icon::Calendar, mint);
            Glyph(dc, Box(259, 142, 19, 19), Icon::Sparkle, lilac);
            Label(dc, Box(24, 242, 400, 30), archive ? L"暂无已完成事项" : L"暂无待办",
                  Px(18), text, true, DT_CENTER);
            if (!archive)
                Label(dc, Box(24, 277, 400, 24), L"新建一项，或从文字和图片中整理",
                      Px(13), muted, false, DT_CENTER);
        }
    }
    else if (page == Page::Edit)
    {
        Label(dc, Box(24, 74, 100, 23), L"事项", Px(13), muted);
        Fill(dc, Box(24, 103, 400, 44), surface, Px(12));
        Label(dc, Box(24, 161, 112, 26), L"截止时间", Px(13), muted);
        Label(dc, Box(24, 251, 100, 24), L"提前提醒", Px(13), muted);
        Glyph(dc, Box(25, 294, 18, 18), Icon::Bell, mint);
        Glyph(dc, Box(25, 347, 18, 18), Icon::Screen, lilac);
        Label(dc, Box(50, 284, 52, 38), L"普通", Px(14), text);
        Label(dc, Box(50, 337, 52, 38), L"全屏", Px(14), text);
    }
    else if (page == Page::Offsets)
    {
        Label(dc, Box(24, 72, 265, 24), L"提前时间", Px(13), muted);
        Label(dc, Box(300, 72, 124, 24), L"已选 " + std::to_wstring(selection.size()) + L" 项",
              Px(13), mint, false, DT_RIGHT);
        Label(dc, Box(24, 313, 320, 24), L"自定义", Px(13), muted);
    }
    else
    {
        Glyph(dc, Box(25, 79, 18, 18), Icon::Sparkle, lilac);
        Label(dc, Box(49, 75, 371, 27), L"粘贴文字或截图，自动拆分多条待办", Px(13), muted);
        Fill(dc, Box(24, 116, 400, 241), surface, Px(16));
        Label(dc, Box(24, 363, 400, 24), g_settings.ddlApiBase.empty() ?
              L"本机识别  ·  仅有日期时默认 23:59" :
              L"确认后发送至已配置的模型  ·  " + g_settings.ddlModel, Px(12), muted);
    }
    Label(dc, Box(22, 389, 404, 28), readable ? status : L"数据读取失败，已禁止覆盖原文件",
          Px(12), warning || !readable ? red : mint, false, DT_CENTER);
}

void DrawControl(const DRAWITEMSTRUCT& d)
{
    using namespace ink;
    const auto dc = d.hDC;
    RECT r = d.rcItem;
    const auto id = d.CtlID;
    if (id == List)
    {
        Fill(dc, r, bg);
        if (d.itemID == UINT(-1) || d.itemData >= tasks.size()) return;
        const auto& task = tasks[d.itemData];
        const auto remaining = task.due - Now();
        const auto tone = task.done ? muted : remaining <= 7200 ? peach : mint;
        InflateRect(&r, 0, -Px(4));
        Fill(dc, r, (d.itemState & ODS_SELECTED) ? hover : surface, Px(16));
        const int x = r.left + Px(13), y = (r.top + r.bottom) / 2;
        Fill(dc, {x,y-Px(17),x+Px(34),y+Px(17)}, BlendColor(surface, tone, 32), Px(17));
        Glyph(dc, {x+Px(8),y-Px(9),x+Px(26),y+Px(9)}, task.done ? Icon::Check : Icon::Clock, tone);
        const LONG left = x + Px(44), right = r.right - Px(128);
        Label(dc, {left, y-Px(22), right, y+Px(2)}, task.title, Px(15), text, true);
        Label(dc, {left, y+Px(2), right, y+Px(22)}, LocalTime(task.due), Px(12), muted);
        Label(dc, {right, r.top, r.right-Px(14), r.bottom},
              task.done ? L"已完成" : Remaining(remaining), Px(12), tone, false, DT_RIGHT);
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
    Fill(dc, r, bg);
    auto fill = primary ? mint : checked ? ink::active : id == Batch ? purple : quiet ? bg : surface;
    auto color = primary ? onMint : checked || id == Tomorrow ? mint : id == Batch ? lilac :
                 id == Remove ? red : quiet || id == Close ? muted : text;
    if (over || focus) fill = BlendColor(fill, text, 18);
    if (d.itemState & ODS_SELECTED) fill = BlendColor(fill, text, 30);
    if (d.itemState & ODS_DISABLED) fill = BlendColor(fill, bg, 135);
    Fill(dc, r, fill, static_cast<int>((primary || id == Batch || id == Finish ? 22 : 13) * factor));
    wchar_t caption[96]{};
    GetWindowTextW(d.hwndItem, caption, 96);
    const int cx = r.right / 2, cy = r.bottom / 2;
    if (id == Back || id == Close)
    {
        Glyph(dc, {cx-Px(9),cy-Px(9),cx+Px(9),cy+Px(9)}, id == Back && !job ? Icon::Back : Icon::Close, color);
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
        Glyph(dc, {r.right-Px(22),cy-Px(7),r.right-Px(8),cy+Px(7)}, Icon::Next, muted);
        r.right -= Px(13);
    }
    const int size = full ? 16 : id >= Choice && wcslen(caption) > 7 ? 10 :
                     primary || id == Batch ? 15 : 13;
    Label(dc, r, caption, static_cast<int>(size * factor), color, primary || id == Batch, DT_CENTER);
}

void Navigate(Page target)
{
    page = target;
    for (HWND child = GetWindow(panel, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
    {
        const int id = GetDlgCtrlID(child);
        bool visible = false;
        switch (page)
        {
        case Page::Home: visible = id <= Batch || id == Archive; break;
        case Page::Edit:
            visible = id == Back || (id >= Title && id <= SaveTask) ||
                (editing >= 0 && (id == Complete || id == Remove)) ||
                (id >= Hour && id <= HourBefore);
            break;
        case Page::Smart: visible = id == Back || id == Source || id == Image || id == Import; break;
        case Page::Offsets: visible = id == Back || id >= Days; break;
        }
        ShowWindow(child, (visible || id == Close) ? SW_SHOWNA : SW_HIDE);
    }
    Status();
}

void Home(bool completed = false, const std::wstring& message = {})
{
    editing = -1;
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
    Set(Title, t.title);
    SelectDue(t.due);
    ordinary = t.notice;
    urgent = t.fullscreen;
    UpdateQuickButtons();
    Set(Complete, t.done ? L"恢复待办" : L"标为完成");
    Set(SaveTask, index < 0 ? L"添加待办" : L"保存修改");
    MoveWindow(Item(SaveTask), Px(index < 0 ? 24 : 246), Px(424),
               Px(index < 0 ? 400 : 178), Px(44), FALSE);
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

void SaveEditor()
{
    Task t;
    t.title = Text(Title);
    t.due = SelectedDue();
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

void ImportRows(const std::wstring& input)
{
    std::vector<Task> rows;
    std::wstring error;
    if (!ParseRows(input, rows, error)) return Status(L"有事项缺少有效的日期或标题，请补充后再确认", true);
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
    if (msg == WM_MOUSEWHEEL)
    {
        const int lines = -3 * GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        if (lines) return SendMessageW(hwnd, EM_LINESCROLL, 0, lines);
    }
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
    for (int id : {Image, Import}) EnableWindow(Item(id), !busy);
    SendMessageW(Item(Source), EM_SETREADONLY, busy, 0);
    Set(Back, busy ? L"取消" : L"返回");
    Set(Import, busy ? L"整理中…" : L"确认");
}

HWND Child(int id, const wchar_t* name, int x, int y, int w, int h, int limit = 0);

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    const int id = GetDlgCtrlID(hwnd);
    if (msg == WM_LBUTTONDOWN && id == Due)
    {
        SetFocus(hwnd);
        SendMessageW(hwnd, WM_KEYDOWN, VK_F4, 0);
        return 0;
    }
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT)
    {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(wp);
        RECT box{};
        GetClientRect(hwnd, &box);
        Fill(dc, box, ink::bg);
        Fill(dc, box, GetFocus() == hwnd ? ink::hover : ink::surface, Px(12));
        const int cy = box.bottom / 2;
        Glyph(dc, {box.right-Px(22),cy-Px(7),box.right-Px(8),cy+Px(7)}, Icon::Down, ink::muted);
        if (id == Due)
        {
            Glyph(dc, {Px(12),cy-Px(9),Px(30),cy+Px(9)}, Icon::Calendar, ink::mint);
            box.left += Px(28);
        }
        box.left += Px(6);
        box.right -= Px(22);
        Label(dc, box, Text(id), Px(14), ink::text, false, DT_CENTER);
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
    }
    const auto result = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == CB_SETCURSEL ||
        msg == DTM_SETSYSTEMTIME || msg == WM_KEYDOWN || msg == WM_LBUTTONUP)
        InvalidateRect(hwnd, nullptr, FALSE);
    return result;
}

void NumberPicker(int id, int x, int y, int w, int max, const wchar_t* unit)
{
    HWND box = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        Px(x), Px(y), Px(w), Px(234), panel,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SetWindowSubclass(box, PickerProc, 1, 0);
    SendMessageW(box, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    SendMessageW(box, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), Px(36));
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
    const int rows = (static_cast<int>(choices.size()) + 3) / 4;
    const int step = std::min(54, 207 / rows);
    for (int i = 0; i < static_cast<int>(choices.size()); ++i)
        Child(Choice + i, OffsetLabel(choices[i]).c_str(), 24 + i % 4 * 102,
              107 + i / 4 * step, 94, step - 7);
}

void PickOffsets(int id)
{
    picking = id;
    selection = id == Notice ? ordinary : urgent;
    if (!Item(Days))
    {
        NumberPicker(Days, 24, 344, 91, 365, L"天");
        NumberPicker(Hours, 122, 344, 96, 23, L"小时");
        NumberPicker(Minutes, 225, 344, 96, 59, L"分钟");
        Child(AddOffset, L"加入", 328, 344, 96, 40);
        Child(ApplyOffsets, L"确定", 24, 424, 400, 44);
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
    ImportRows(result->rows);
}

void Action(int id, int code)
{
    if (alert) return;
    if (code == CBN_SELCHANGE && (id == Hour || id == Minute || (id >= Days && id <= Minutes)))
    {
        InvalidateRect(Item(id), nullptr, FALSE);
        return;
    }
    if (id == List && code == LBN_SELCHANGE)
    {
        const auto row = SendMessageW(Item(List), LB_GETCURSEL, 0, 0);
        if (row != LB_ERR) Editor(static_cast<int>(SendMessageW(Item(List), LB_GETITEMDATA, row, 0)));
        return;
    }
    if (code != BN_CLICKED) return;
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
    case Remove:
        if (editing >= 0)
        {
            const auto index = editing;
            if (id == Remove && MessageBoxW(panel, L"确定删除这条截止事项和全部提醒？",
                L"删除事项", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) break;
            if (alert || editing != index) break;
            auto updated = tasks;
            if (id == Remove) updated.erase(updated.begin() + index);
            else updated[index].done = !updated[index].done;
            if (Commit(std::move(updated)))
                Home(id == Remove && archive, id == Remove ? L"已删除" :
                     tasks[index].done ? L"已完成" : L"已恢复到待办");
        }
        break;
    case Image: Attach(false); break;
    case Import: StartExtract(); break;
    }
}

LRESULT CALLBACK HoverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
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

HWND Child(int id, const wchar_t* name, int x, int y, int w, int h, int limit)
{
    const bool list = id == List;
    const bool multi = id == Source;
    if (limit && !multi)
    {
        y += 7;
        h -= 14;
    }
    const DWORD style = WS_CHILD | WS_TABSTOP |
        (list ? LBS_OWNERDRAWFIXED | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT :
         limit ? (multi ? ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL :
                    ES_AUTOHSCROLL) : BS_OWNERDRAW);
    auto wnd = CreateWindowExW(0, list ? L"LISTBOX" : limit ? L"EDIT" : L"BUTTON", name,
        style, Px(x), Px(y), Px(w), Px(h), panel, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(wnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    if (!limit && !list) SetWindowSubclass(wnd, HoverProc, 2, 0);
    if (id >= Choice && page == Page::Offsets) ShowWindow(wnd, SW_SHOWNA);
    if (limit)
    {
        SendMessageW(wnd, EM_SETLIMITTEXT, limit, 0);
        SendMessageW(wnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Px(9), Px(9)));
        if (multi)
        {
            RECT r{};
            GetClientRect(wnd, &r);
            InflateRect(&r, -Px(8), -Px(6));
            SendMessageW(wnd, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&r));
        }
    }
    return wnd;
}

void CreateControls()
{
    font = MakeFont(Px(14), false);
    Child(List, L"", 24, 69, 400, 320);
    SendMessageW(Item(List), LB_SETITEMHEIGHT, 0, Px(80));
    Child(NewTask, L"新建", 230, 424, 194, 44);
    Child(Batch, L"智能整理", 24, 424, 194, 44);
    Child(Archive, L"已完成", 294, 20, 86, 34);
    Child(Back, L"返回", 24, 20, 34, 34);
    Child(Close, L"关闭", 390, 20, 34, 34);
    Child(Title, L"", 30, 108, 388, 34, 150);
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
    NumberPicker(Hour, 216, 193, 100, 23, L"时");
    NumberPicker(Minute, 324, 193, 100, 59, L"分");
    Child(Tomorrow, L"明天 23:59", 332, 158, 92, 31);
    for (int i = 0; i < 4; ++i)
        Child(DayBefore + i, OffsetLabel(quick[i]).c_str(), 100 + (i % 2) * 93,
              284 + (i / 2) * 53, 86, 38);
    Child(Notice, L"", 286, 284, 138, 38);
    Child(Full, L"", 286, 337, 138, 38);
    Child(SaveTask, L"", 246, 424, 178, 44);
    Child(Complete, L"", 98, 424, 138, 44);
    Child(Remove, L"删除", 24, 424, 65, 44);
    auto source = Child(Source, L"", 32, 127, 384, 217, 12000);
    SetWindowSubclass(source, InputProc, 1, 0);
    Child(Image, L"添加图片", 24, 424, 150, 44);
    Child(Import, L"确认", 186, 424, 238, 44);
    SetTimer(panel, 1, 1000, nullptr);
    Home();
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
        panel = hwnd;
        CreateControls();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd, &ps);
        PaintPanel(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        DrawControl(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_NCHITTEST:
    {
        const auto hit = DefWindowProcW(hwnd, msg, wp, lp);
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ScreenToClient(hwnd, &pt);
        if (hit == HTCLIENT && pt.y < Px(65) &&
            ChildWindowFromPointEx(hwnd, pt, CWP_SKIPINVISIBLE) == hwnd) return HTCAPTION;
        return hit;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_MEASUREITEM:
        reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = Px(80);
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC:
    {
        auto dc = reinterpret_cast<HDC>(wp);
        const bool list = reinterpret_cast<HWND>(lp) == Item(List);
        SetTextColor(dc, ink::text);
        SetBkColor(dc, list ? ink::bg : ink::surface);
        SetDCBrushColor(dc, list ? ink::bg : ink::surface);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND: Action(LOWORD(wp), HIWORD(wp)); return 0;
    case WM_TIMER:
    {
        PollJob();
        static Time minute = 0;
        if (Now() / 60 != minute)
        {
            minute = Now() / 60;
            InvalidateRect(Item(List), nullptr, TRUE);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        job.reset();
        std::string().swap(attachment);
        panel = nullptr;
        editing = -1;
        break;
    case WM_NCDESTROY:
        DeleteObject(font);
        font = nullptr;
        hovered = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void PaintAlert(HDC dc, HWND hwnd)
{
    if (active < 0) return;
    RECT screen{};
    GetClientRect(hwnd, &screen);
    // Draw directly to the display DC. No screen-sized DIB or wallpaper cache.
    Fill(dc, screen, ink::bg);
    const auto& t = tasks[active];
    const int cy = screen.bottom / 2;
    const auto line = [&](const std::wstring& text, int y, int size, COLORREF color, bool bold) {
        int center = cy + static_cast<int>(y * alertScale);
        int px = static_cast<int>(size * alertScale);
        Label(dc, {40, center - px, screen.right - 40, center + px}, text, px, color, bold, DT_CENTER);
    };
    const int cx = screen.right / 2;
    auto px = [](int n) { return static_cast<int>(n * alertScale); };
    Fill(dc, {cx-px(33),cy-px(215),cx+px(33),cy-px(149)}, ink::active, px(24));
    Glyph(dc, {cx-px(16),cy-px(198),cx+px(16),cy-px(166)}, Icon::Clock, ink::mint);
    line(t.title, -90, 36, ink::text, true);
    line(Remaining(t.due - Now()), -12, 42, ink::mint, true);
    line(L"截止于  " + LocalTime(t.due), 54, 17, ink::muted, false);
    line(L"按 Esc 关闭本次提醒", 220, 13, ink::muted, false);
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
    bool saved = Commit(std::move(updated));
    CloseAlert();
    if (!saved)
    {
        nextEvent = Now() + 60;
        MessageBoxW(owner, L"提醒状态保存失败，一分钟后重试。", L"DDL 提醒", MB_ICONWARNING);
    }
    if (panel)
    {
        RefreshList();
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
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

void OpenAlert(int index)
{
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
        const DWORD style = WS_POPUP | WS_SYSMENU | WS_CLIPCHILDREN;
        RECT r = Box(0, 0, width, height);
        AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_TOOLWINDOW, GetIslandDpi());
        const int pw = r.right - r.left, ph = r.bottom - r.top;
        if (!CreateWindowExW(WS_EX_TOOLWINDOW, panelClass, L"灵动岛  ·  DDL 提醒",
            style, work.left + (w - pw) / 2, work.top + (h - ph) / 2, pw, ph,
            owner, nullptr, GetModuleHandleW(nullptr), nullptr)) return;
        const BOOL dark = TRUE;
        const DWORD corners = 2; // DWMWCP_ROUND on Windows 11
        DwmSetWindowAttribute(panel, 33, &corners, sizeof(corners));
        SetWindowRgn(panel, CreateRoundRectRgn(0, 0, pw + 1, ph + 1, Px(40), Px(40)), TRUE);
        DwmSetWindowAttribute(panel, 20, &dark, sizeof(dark));
    }
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    SetFocus(Item(page == Page::Home ? NewTask : page == Page::Smart ? Source :
                  page == Page::Offsets ? Choice : Title));
}

void Shutdown()
{
    CloseAlert();
    if (panel) DestroyWindow(panel);
    tasks.clear();
    owner = nullptr;
}

bool FilterMessage(MSG& msg)
{
    HWND wnd = alert ? alert : panel;
    if (!wnd || (msg.hwnd != wnd && !IsChild(wnd, msg.hwnd))) return false;
    if (!alert && msg.message == WM_KEYDOWN)
    {
        const auto id = GetDlgCtrlID(msg.hwnd);
        if ((id == Hour || id == Minute || (id >= Days && id <= Minutes)) &&
            SendMessageW(msg.hwnd, CB_GETDROPPEDSTATE, 0, 0)) return false;
        if (id == Due && DateTime_GetMonthCal(msg.hwnd)) return false;
    }
    if (!alert && msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000))
    {
        const auto id = GetDlgCtrlID(msg.hwnd);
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
        else if (id == Hour || id == Minute || (id >= Days && id <= Minutes))
            SendMessageW(msg.hwnd, CB_SHOWDROPDOWN, TRUE, 0);
        else if (id == Due) SendMessageW(msg.hwnd, WM_KEYDOWN, VK_F4, 0);
        else if (id == List) Action(List, LBN_SELCHANGE);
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
