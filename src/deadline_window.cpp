#include "deadlines.h"
#include "deadline_input.h"
#include "app_state.h"
#include "layout.h"
#include "settings_dialog.h"
#include "theme.h"
#include "color_util.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#pragma comment(lib, "comdlg32.lib")

namespace ddl
{
namespace
{
constexpr wchar_t panelClass[] = L"DynamicIslandDeadlines";
constexpr wchar_t alertClass[] = L"DynamicIslandDeadlineAlert";
constexpr int width = 788, height = 548;
enum Control : UINT
{
    List = 100, NewTask, Batch, Title, Due, Tomorrow, Notice, Full, SaveTask,
    Complete, Remove, Source, Image, Local, Ai, Config, Preview, Import,
    Acknowledge, Finish
};

HWND owner = nullptr, panel = nullptr, alert = nullptr;
std::vector<Task> tasks;
std::wstring path;
bool readable = true;
int editing = -1, active = -1;
Time nextEvent = 0;
bool batch = false;
std::wstring status;
bool warning = false;
float scale = 1, alertScale = 1;
HFONT font = nullptr;
HBRUSH editBrush = nullptr;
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

void Fill(HDC dc, RECT r, COLORREF color, int radius = 0)
{
    auto brush = CreateSolidBrush(color);
    if (radius == 0) FillRect(dc, &r, brush);
    else
    {
        const auto old = SelectObject(dc, brush);
        const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
        SelectObject(dc, pen);
        SelectObject(dc, old);
    }
    DeleteObject(brush);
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
    const auto face = MakeFont(pixels, bold);
    const auto old = SelectObject(dc, face);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
              DT_NOPREFIX | align);
    SelectObject(dc, old);
    DeleteObject(face);
}

void Status(const std::wstring& s = {}, bool error = false)
{
    status = s;
    warning = error;
    InvalidateRect(panel, nullptr, FALSE);
}

void RefreshList()
{
    if (!panel) return;
    HWND list = Item(List);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    std::vector<int> order(tasks.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) {
        const auto& x = tasks[a];
        const auto& y = tasks[b];
        return x.done != y.done ? !x.done : x.due < y.due;
    });
    for (int i : order)
    {
        auto row = SendMessageW(list, LB_ADDSTRING, 0, i);
        if (i == editing) SendMessageW(list, LB_SETCURSEL, row, 0);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    ShowWindow(list, tasks.empty() ? SW_HIDE : SW_SHOWNA);
    InvalidateRect(list, nullptr, TRUE);
    InvalidateRect(panel, nullptr, FALSE);
}

void PaintPanel(HDC dc)
{
    const auto& p = GetThemePalette();
    const auto muted = p.panelTextSecondary;
    const auto fg = p.panelText;
    Fill(dc, Box(0, 0, width, height), p.panelBackground);
    Fill(dc, Box(318, 16, 454, 516), p.panelSurface, Px(16));
    auto label = [&](int x, int y, int w, int h, const std::wstring& s, int size,
                     COLORREF color, bool bold = false) {
        Label(dc, Box(x, y, w, h), s, Px(size), color, bold);
    };
    const auto count = std::count_if(tasks.begin(), tasks.end(), [](const Task& t) { return !t.done; });
    label(22, 20, 175, 36, L"DDL 提醒", 24, fg, true);
    label(208, 24, 104, 28, std::to_wstring(count) + L" 项待办", 13, p.accent, true);
    label(22, 62, 280, 22, L"按截止时间排序  ·  已完成置底", 12, muted);
    if (tasks.empty())
    {
        label(44, 205, 244, 34, L"还没有截止事项", 17, fg, true);
        label(44, 243, 244, 24, L"手动新建，或粘贴通知批量整理", 13, muted);
    }
    label(342, 35, 390, 32, batch ? L"智能整理" : editing < 0 ? L"新建截止事项" : L"编辑截止事项",
          20, fg, true);
    if (!batch)
    {
        for (int y : {111, 192, 270, 346})
            Fill(dc, Box(342, y, y == 192 ? 278 : 406, 34), p.panelBackground, Px(7));
        label(342, 84, 390, 22, L"事项", 13, muted);
        label(342, 166, 390, 22, L"截止时间  ·  本地时间", 13, muted);
        label(342, 244, 390, 22, L"普通提醒  ·  灵动岛提示", 13, muted);
        label(342, 320, 390, 22, L"全屏提醒  ·  游戏全屏时延后", 13, muted);
        label(342, 393, 410, 22, L"提前量用逗号分隔，例 1d, 12h, 30m。留空关闭该类。", 12, muted);
    }
    else
    {
        label(342, 73, 410, 22, L"输入通知、聊天记录，或在下方粘贴截图（Ctrl+V）", 12, muted);
        label(342, 246, 410, 22, L"本机不联网。AI 整理会把文字和附图发送到所设接口。", 12, muted);
        label(342, 274, 410, 22, L"核对后添加  ·  每行一项  YYYY-MM-DD HH:MM | 标题", 12, fg, true);
        label(342, 465, 250, 22, L"普通  1 天、12 小时", 12, muted);
        label(342, 488, 250, 22, L"全屏  2 小时、1 小时", 12, muted);
    }
    const auto message = readable ? status : L"数据读取失败，已禁止覆盖原文件";
    label(342, 420, 410, 36, message, 12,
          warning || !readable ? (p.dark ? RGB(255,147,124) : RGB(185,49,24)) : p.accent);
}

void DrawControl(const DRAWITEMSTRUCT& d)
{
    const auto& p = GetThemePalette();
    const auto dc = d.hDC;
    RECT r = d.rcItem;
    if (d.CtlID == List)
    {
        Fill(dc, r, p.panelBackground);
        if (d.itemID == UINT(-1) || d.itemData >= tasks.size()) return;
        const auto& task = tasks[d.itemData];
        const bool selected = (d.itemState & ODS_SELECTED) != 0;
        const auto remaining = task.due - Now();
        const auto tone = task.done ? p.panelTextSecondary :
            remaining <= 7200 ? (p.dark ? RGB(255,151,108) : RGB(191,68,22)) : p.accent;
        InflateRect(&r, -Px(2), -Px(3));
        Fill(dc, r, selected ? BlendColor(p.panelSurface, p.accent, 40) : p.panelSurface, Px(10));
        Fill(dc, {r.left + Px(11), r.top + Px(14), r.left + Px(15), r.bottom - Px(14)},
             tone, Px(2));
        r.left += Px(25);
        r.right -= Px(10);
        Label(dc, {r.left, r.top + Px(5), r.right, r.top + Px(31)}, task.title, Px(15),
              task.done ? p.panelTextSecondary : p.panelText, true);
        Label(dc, {r.left, r.top + Px(32), r.right, r.bottom - Px(5)},
              LocalTime(task.due).substr(5) + L"  ·  " + (task.done ? L"已完成" : Remaining(remaining)),
              Px(12), tone);
        return;
    }
    const bool full = GetParent(d.hwndItem) == alert;
    const auto factor = full ? alertScale : scale;
    const bool primary = d.CtlID == SaveTask || d.CtlID == Import ||
                         d.CtlID == Acknowledge || d.CtlID == (batch ? Batch : NewTask);
    const COLORREF bg = full ? RGB(20,25,39) : d.CtlID == NewTask || d.CtlID == Batch ?
                        p.panelBackground : p.panelSurface;
    Fill(dc, r, bg);
    auto fill = full ? (primary ? RGB(128,224,204) : RGB(47,57,76)) :
                (primary ? p.accent : p.panelSurfaceHover);
    if (d.itemState & ODS_SELECTED) fill = BlendColor(fill, RGB(0,0,0), 45);
    if (d.itemState & ODS_DISABLED) fill = BlendColor(fill, bg, 135);
    Fill(dc, r, fill, static_cast<int>(9 * factor));
    wchar_t title[96]{};
    GetWindowTextW(d.hwndItem, title, 96);
    auto color = full ? (primary ? RGB(13,40,44) : RGB(240,244,250)) :
                 (primary ? p.accentText : p.panelText);
    if (d.CtlID == Remove) color = p.dark ? RGB(255,150,130) : RGB(184,53,35);
    Label(dc, r, title, static_cast<int>((full ? 17 : 13) * factor), color, true, DT_CENTER);
    if (d.itemState & ODS_FOCUS)
    {
        InflateRect(&r, -4, -4);
        DrawFocusRect(dc, &r);
    }
}

void Editor(int index)
{
    batch = false;
    editing = index;
    const Task blank;
    const Task& t = index < 0 ? blank : tasks[index];
    Set(Title, t.title);
    Set(Due, index < 0 ? LocalTime(Now() + 86400).substr(0, 10) + L" 23:59" : LocalTime(t.due));
    Set(Notice, FormatOffsets(t.notice));
    Set(Full, FormatOffsets(t.fullscreen));
    Set(Complete, t.done ? L"恢复待办" : L"标为完成");
    Set(SaveTask, index < 0 ? L"添加提醒" : L"保存修改");
    for (int i = Title; i <= Import; ++i)
    {
        const bool visible = i <= SaveTask || (i <= Remove && index >= 0);
        ShowWindow(Item(i), visible ? SW_SHOWNA : SW_HIDE);
    }
    RefreshList();
    Status();
    SetFocus(Item(Title));
}

void ShowBatch()
{
    batch = true;
    editing = -1;
    SendMessageW(Item(List), LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    for (int i = Title; i <= Import; ++i)
        ShowWindow(Item(i), i >= Source ? SW_SHOWNA : SW_HIDE);
    Status();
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
    t.due = ParseTime(Text(Due));
    if (t.title.empty()) return Status(L"请填写事项标题", true);
    if (!t.due || (t.due <= Now() && (editing < 0 || t.due != tasks[editing].due)))
        return Status(L"请输入未来的本地时间，例如 2027-03-01 18:00", true);
    if (!ParseOffsets(Text(Notice), t.notice) || !ParseOffsets(Text(Full), t.fullscreen) ||
        !ValidTask(t))
        return Status(L"至少保留一个提醒，支持 d、h、m 或天、小时、分钟", true);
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
    if (Commit(std::move(updated)))
    {
        Editor(editing < 0 ? static_cast<int>(tasks.size()) - 1 : editing);
        Status(L"已保存。灵动岛运行时会按时提醒。");
    }
}

void ImportRows()
{
    std::vector<Task> rows;
    std::wstring error;
    if (!ParseRows(Text(Preview), rows, error)) return Status(error, true);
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
        Set(Preview, L"");
        std::string().swap(attachment);
        Set(Image, L"选图片");
        RefreshList();
        Status(L"已添加 " + std::to_wstring(count) + L" 项，可点左侧任务单独调整提醒");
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
        Set(Image, L"选图片");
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
    Status(L"已附加 1 张图片，选择本机提取或 AI 整理");
}

LRESULT CALLBACK InputProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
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
    for (int id : {Image, Local, Ai, Import}) EnableWindow(Item(id), !busy);
    SendMessageW(Item(Source), EM_SETREADONLY, busy, 0);
    SendMessageW(Item(Preview), EM_SETREADONLY, busy, 0);
}

void StartExtract(bool ai)
{
    if (job) return;
    static std::weak_ptr<Extraction> outstanding;
    if (!outstanding.expired()) return Status(L"上一条请求仍在处理，请稍后再试", true);
    const auto text = Text(Source);
    if (text.empty() && attachment.empty()) return Status(L"请先输入文字或粘贴图片", true);
    AiApiSettings settings;
    if (ai)
    {
        settings = {g_settings.aiApiBase, g_settings.aiApiKey, {}, g_settings.aiSummaryModel};
        if (MessageBoxW(panel, (L"将本次文字和附图发送至以下接口进行整理，是否继续？\n\n" +
            settings.baseUrl + L"\n模型  " + settings.summaryModel).c_str(),
            L"AI 整理", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    }
    Set(Preview, L"");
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
    std::wstring rows;
    for (auto c : result->rows)
    {
        if (c == L'\r') continue;
        if (c == L'\n') rows += L'\r';
        rows += c;
    }
    Set(Preview, rows);
    Status(L"请核对日期与内容。未指定时间的日期默认 23:59。");
}

void Action(int id, int code)
{
    if (alert) return;
    if (id == List && code == LBN_SELCHANGE)
    {
        const auto row = SendMessageW(Item(List), LB_GETCURSEL, 0, 0);
        if (row != LB_ERR) Editor(static_cast<int>(SendMessageW(Item(List), LB_GETITEMDATA, row, 0)));
        return;
    }
    if (code != BN_CLICKED) return;
    switch (id)
    {
    case NewTask: Editor(-1); break;
    case Batch: ShowBatch(); break;
    case Tomorrow: Set(Due, LocalTime(Now() + 86400).substr(0, 10) + L" 23:59"); break;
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
            if (Commit(std::move(updated))) Editor(id == Remove ? -1 : index);
        }
        break;
    case Image: Attach(false); break;
    case Local: StartExtract(false); break;
    case Ai: StartExtract(true); break;
    case Config: ShowSettingsDialog(owner, true); break;
    case Import: if (!job) ImportRows(); break;
    }
}

HWND Child(int id, const wchar_t* name, int x, int y, int w, int h, int limit = 0)
{
    const bool list = id == List;
    const bool multi = id == Source || id == Preview;
    if (limit && !multi)
    {
        y += 7;
        h -= 14;
    }
    const DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        (list ? LBS_OWNERDRAWFIXED | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT :
         limit ? (multi ? ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL :
                    ES_AUTOHSCROLL) : BS_OWNERDRAW);
    auto wnd = CreateWindowExW(0, list ? L"LISTBOX" : limit ? L"EDIT" : L"BUTTON", name,
        style, Px(x), Px(y), Px(w), Px(h), panel, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(wnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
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
    editBrush = CreateSolidBrush(GetThemePalette().panelBackground);
    Child(List, L"", 16, 96, 288, 362);
    SendMessageW(Item(List), LB_SETITEMHEIGHT, 0, Px(72));
    Child(NewTask, L"+  新建", 20, 474, 132, 40);
    Child(Batch, L"智能整理", 162, 474, 138, 40);
    Child(Title, L"", 342, 111, 406, 34, 150);
    Child(Due, L"", 342, 192, 278, 34, 16);
    Child(Tomorrow, L"明天 23:59", 630, 192, 118, 34);
    Child(Notice, L"", 342, 270, 406, 34, 160);
    Child(Full, L"", 342, 346, 406, 34, 160);
    Child(SaveTask, L"", 616, 474, 132, 40);
    Child(Complete, L"", 431, 474, 115, 40);
    Child(Remove, L"删除", 342, 474, 79, 40);
    auto source = Child(Source, L"", 342, 100, 406, 94, 12000);
    SetWindowSubclass(source, InputProc, 1, 0);
    Child(Image, L"选图片", 342, 204, 86, 34);
    Child(Local, L"本机提取", 436, 204, 96, 34);
    Child(Ai, L"AI 整理", 540, 204, 98, 34);
    Child(Config, L"接口设置", 646, 204, 102, 34);
    Child(Preview, L"", 342, 302, 406, 114, 30000);
    Child(Import, L"批量添加", 616, 474, 132, 40);
    SetTimer(panel, 1, 1000, nullptr);
    Editor(-1);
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
    case WM_MEASUREITEM:
        reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = Px(72);
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC:
    {
        const auto& p = GetThemePalette();
        auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, p.panelText);
        SetBkColor(dc, p.panelBackground);
        return reinterpret_cast<LRESULT>(editBrush);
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
        DeleteObject(editBrush);
        font = nullptr;
        editBrush = nullptr;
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
    Fill(dc, screen, RGB(20,25,39));
    const auto& t = tasks[active];
    const int cy = screen.bottom / 2;
    const auto line = [&](const std::wstring& text, int y, int size, COLORREF color, bool bold) {
        int center = cy + static_cast<int>(y * alertScale);
        int px = static_cast<int>(size * alertScale);
        Label(dc, {40, center - px, screen.right - 40, center + px}, text, px, color, bold, DT_CENTER);
    };
    line(L"D D L    /    截止提醒", -175, 18, RGB(128,224,204), true);
    line(t.title, -85, 38, RGB(246,248,255), true);
    line(Remaining(t.due - Now()), 0, 46, RGB(128,224,204), true);
    line(L"截止于  " + LocalTime(t.due), 68, 19, RGB(189,199,221), false);
    line(L"Esc 关闭本次提醒   ·   不影响其他程序运行", 221, 14, RGB(154,166,191), false);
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
        const DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        RECT r = Box(0, 0, width, height);
        AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_TOOLWINDOW, GetIslandDpi());
        const int pw = r.right - r.left, ph = r.bottom - r.top;
        if (!CreateWindowExW(WS_EX_TOOLWINDOW, panelClass, L"灵动岛  ·  DDL 提醒",
            style, work.left + (w - pw) / 2, work.top + (h - ph) / 2, pw, ph,
            owner, nullptr, GetModuleHandleW(nullptr), nullptr)) return;
        const BOOL dark = GetThemePalette().dark;
        DwmSetWindowAttribute(panel, 20, &dark, sizeof(dark));
    }
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    SetFocus(Item(batch ? Source : Title));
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
    if (!alert && msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000))
    {
        const auto id = GetDlgCtrlID(msg.hwnd);
        if (id == Source && msg.wParam == 'V' && IsClipboardFormatAvailable(CF_BITMAP) &&
            !IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            Attach(true);
            return true;
        }
        if (msg.wParam == 'A' && (id == Title || id == Due || id == Notice ||
            id == Full || id == Source || id == Preview))
        {
            SendMessageW(msg.hwnd, EM_SETSEL, 0, -1);
            return true;
        }
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
    {
        SendMessageW(wnd, WM_CLOSE, 0, 0);
        return true;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB)
    {
        SetFocus(GetNextDlgTabItem(wnd, msg.hwnd, (GetKeyState(VK_SHIFT) & 0x8000) != 0));
        return true;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && !alert &&
        (!batch || (GetKeyState(VK_CONTROL) & 0x8000)))
    {
        if (batch) { if (!job) ImportRows(); }
        else if (GetDlgCtrlID(msg.hwnd) >= Title && GetDlgCtrlID(msg.hwnd) <= Full) SaveEditor();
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
