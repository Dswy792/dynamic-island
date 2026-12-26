// Exercise real Win32 controls without starting the app, loading user settings,
// registering a tray icon, requesting notification access or recording audio.
#include <windows.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <psapi.h>
#include "deadlines.h"
#include "deadline_input.h"
#include "settings.h"
#include "panel_ui.h"
#include "theme.h"

#include <cstdio>
#include <cstdlib>

#include "animation.h"
#include "app_state.h"
#include "layout.h"
#include "recording_dialogs.h"
#include "timer_window.h"

namespace
{
void Check(bool ok, const char* description)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL: %s\n", description);
        std::exit(1);
    }
    std::printf("PASS: %s\n", description);
}

HWND TestWindow(const wchar_t* className, const wchar_t* title = nullptr)
{
    HWND hwnd = nullptr;
    while ((hwnd = FindWindowExW(nullptr, hwnd, className, title)) != nullptr)
        if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId())
            return hwnd;
    return nullptr;
}

LPARAM At(int x, int y)
{
    return MAKELPARAM(ScaleDip(x), ScaleDip(y));
}

void Click(HWND hwnd, int x, int y)
{
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, At(x, y));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, At(x, y));
}

BOOL CALLBACK CheckMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM)
{
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    Check(GetMonitorInfoW(monitor, &info) != FALSE, "monitor work area available");
    g_settings.position = ISLAND_POS_CUSTOM;
    g_settings.customX = info.rcWork.left + 30;
    g_settings.customY = info.rcWork.top + 20;
    const float circles[] = {0, 0};
    const auto cluster = ComputeIslandClusterGeometry(0, 0, circles, -1, false, {});
    const RECT area = GetIslandWorkArea();
    Check(EqualRect(&area, &info.rcWork) && cluster.capsule.left >= area.left &&
          cluster.capsule.right <= area.right && GetIslandClusterTriggerRect().top == area.top,
          "custom position, capsule and reveal area share a monitor");
    return TRUE;
}

SIZE_T PrivateBytes()
{
    PROCESS_MEMORY_COUNTERS_EX memory{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                         sizeof(memory));
    return memory.PrivateUsage / 1024;
}

// Keep the real controls and visibility checks without putting a test
// reminder over the user's desktop. Only hook windows on this test thread.
int promptAnswer = IDCANCEL;
int promptCount = 0;
bool themedButtons = true;

LRESULT CALLBACK PositionTestWindow(int code, WPARAM wp, LPARAM lp)
{
    if (code == HCBT_CREATEWND)
    {
        auto* create = reinterpret_cast<CBT_CREATEWND*>(lp)->lpcs;
        if (!(create->style & WS_CHILD))
        {
            create->x = GetSystemMetrics(SM_XVIRTUALSCREEN) - 20000;
            create->y = GetSystemMetrics(SM_YVIRTUALSCREEN) - 20000;
        }
    }
    if (code == HCBT_ACTIVATE)
    {
        HWND window = reinterpret_cast<HWND>(wp);
        wchar_t name[32]{};
        GetClassNameW(window, name, 32);
        if (wcscmp(name, L"#32770") == 0)
        {
            ++promptCount;
            for (int id : {IDOK, IDCANCEL})
                themedButtons &= (GetWindowLongW(GetDlgItem(window, id), GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW;
            SetWindowPos(window, nullptr, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
            PostMessageW(GetDlgItem(window, promptAnswer), BM_CLICK, 0, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void TestDeadlines(HWND owner)
{
    using namespace ddl;
    const auto now = ParseTime(L"2026-12-31 15:00");
    Check(now && LocalTime(now) == L"2026-12-31 15:00" && !ParseTime(L"2026-02-29 13:00") &&
          !ParseTime(L"2026-12-30 24:00"), "local calendar round trip and invalid dates");
    std::wstring error;
    std::vector<Task> rows;
    Check(ParseRows(ExtractLocal(L"明天上午九点考试，今晚十一点睡觉，后天取快递；两小时后优先级0交报告", now),
                    rows, error, now) && rows.size() == 4 && rows[0].priority == 5 &&
          rows[1].priority == 1 && rows[2].priority == 2 && rows[3].priority == 0 &&
          rows[3].title == L"交报告", "offline priority uses meaning and explicit overrides");
    Check(ParseRows(L"+45s | P0 | 提醒我看邮件\n2027-02-01 12:00 | P5 | 签约\n+90s | 提交作业",
                    rows, error, now) && rows.size() == 3 && rows[0].priority == 0 &&
          rows[0].title == L"看邮件" && rows[1].priority == 5 && rows[1].title == L"签约" &&
          rows[2].priority == 4, "model priority works with countdowns and legacy responses");

    Task ordinary, exam;
    ordinary.due = now + 6 * 3600;
    exam.due = now + 24 * 3600;
    exam.priority = 5;
    Check(ordinary.priority == 3 && TaskBefore(exam, ordinary, SortMode::Priority, now) &&
          TaskBefore(ordinary, exam, SortMode::Deadline, now), "priority and deadline are independent");
    Check(TaskBefore(exam, ordinary, SortMode::Balanced, now) &&
          TaskBefore(ordinary, exam, SortMode::Balanced, now + 5 * 3600),
          "balanced ranking favors priority slightly and lets a close deadline overtake it");
    Check(TaskBefore(exam, ordinary, SortMode::Remaining, now + 7 * 3600) &&
          TaskBefore(exam, ordinary, SortMode::Remaining, now + 25 * 3600) &&
          TaskBefore(ordinary, exam, SortMode::Deadline, now + 25 * 3600),
          "remaining ranking separates upcoming tasks and orders missed tasks by recency");
    exam.due = ordinary.due;
    Check(TaskBefore(exam, ordinary, SortMode::Balanced, now) &&
          !TaskBefore(exam, exam, SortMode::Balanced, now), "ranking tie is deterministic");
    const auto parsed = ExtractLocal(L"明天下午3点交报告，后天18:30做展示\n下周一交稿", now);
    Check(ParseRows(parsed, rows, error) && rows.size() == 3 &&
          rows[0].due == ParseTime(L"2027-01-01 15:00") && rows[0].title == L"交报告" &&
          rows[1].due == ParseTime(L"2027-01-02 18:30") &&
          rows[2].due == ParseTime(L"2027-01-04 23:59"), "offline multi-task extraction across year end");
    Check(!ParseRows(L"2027-02-01 12:00 | A\ninvalid", rows, error) && rows.empty(),
          "invalid extraction rejects the entire import");
    Check(ParseRows(ExtractLocal(L"明天下午两点半前发初稿", now), rows, error) &&
          rows[0].due == ParseTime(L"2027-01-01 14:30") && rows[0].title == L"发初稿",
          "Chinese clock numerals and half hours");
    Check(ParseRows(ExtractLocal(L"明早九点开会，下午三点交稿、明晚八点回访", now), rows, error) &&
          rows.size() == 3 && rows[0].due == ParseTime(L"2027-01-01 09:00") &&
          rows[1].due == ParseTime(L"2027-01-01 15:00") && rows[1].title == L"交稿" &&
          rows[2].due == ParseTime(L"2027-01-01 20:00"), "shared day, morning and evening shorthand");
    Check(ParseRows(ExtractLocal(L"明天下午三点开会 后天交作业", now), rows, error) &&
          rows.size() == 2 && rows[0].title == L"开会" && rows[1].title == L"交作业",
          "space-separated tasks with multiple dates");
    Check(ParseRows(ExtractLocal(L"2028 · 03 · 15 18:30 Submit report", now), rows, error) &&
          rows.size() == 1 && rows[0].due == ParseTime(L"2028-03-15 18:30") &&
          rows[0].title == L"Submit report", "OCR date separators and spacing");
    Check(ParseRows(ExtractLocal(L"明天08:30我要交实验报告", now), rows, error) &&
          rows.size() == 1 && rows[0].title == L"交实验报告" &&
          rows[0].due == ParseTime(L"2027-01-01 08:30"), "calendar title loses leading intent only");
    Check(ParseRows(ExtractLocal(L"我要在明天下午三点前交报告，后天请提醒我：我要交作业", now),
                    rows, error) && rows.size() == 2 && rows[0].title == L"交报告" &&
          rows[1].title == L"交作业", "intent before date and stacked request phrases");
    Check(ParseRows(L"2027-01-01 03:50 | 我要交作业\n+60s | 我要交报告", rows, error, now) &&
          rows.size() == 2 && rows[0].title == L"交作业" && rows[1].title == L"交报告",
          "model rows and countdown titles share cleanup");
    Check(ParseRows(ExtractLocal(L"明天整理《我要放假》；后天在线提交申请；一分钟后请假", now),
                    rows, error, now) && rows.size() == 3 && rows[0].title == L"整理《我要放假》" &&
          rows[1].title == L"在线提交申请" && rows[2].title == L"请假",
          "preserve meaningful words and embedded intent");
    Check(!ParseRows(ExtractLocal(L"明天我要", now), rows, error),
          "intent alone cannot create an empty title");
    const auto clickTime = ParseTime(L"2026-12-31 23:59") + 47;
    auto countdown = [&](const std::wstring& input) {
        return ParseRows(ExtractLocal(input, clickTime), rows, error, clickTime);
    };
    Check(countdown(L"再过一分钟我要提交作业") && rows.size() == 1 &&
          rows[0].title == L"提交作业" && rows[0].due == clickTime + 60 &&
          LocalTime(rows[0].due) == L"2027-01-01 00:00",
          "one minute countdown preserves seconds at midnight");
    Arm(rows[0], clickTime + 2);
    Check(!Pending(rows[0], clickTime + 59).at &&
          Pending(rows[0], clickTime + 60).at == rows[0].due &&
          Pending(rows[0], clickTime + 60).fullscreen,
          "no early countdown alert, fullscreen at zero despite parsing latency");
    Check(countdown(L"１０ 分钟后提醒我交稿，半小时后取快递，明天下午三点开会") && rows.size() == 3 &&
          rows[0].due == clickTime + 600 && rows[0].title == L"交稿" &&
          rows[1].due == clickTime + 1800 && rows[2].due == ParseTime(L"2027-01-01 15:00") &&
          rows[2].fullscreen == std::vector<int>({120, 60}), "mixed countdown and calendar tasks");
    Check(countdown(L"一个半小时后发邮件；2小时30分钟后看结果；再过三十秒提醒我关火") &&
          rows.size() == 3 && rows[0].due == clickTime + 5400 &&
          rows[0].fullscreen == std::vector<int>({60, 0}) && rows[1].due == clickTime + 9000 &&
          rows[1].fullscreen == std::vector<int>({120, 60, 0}) && rows[2].due == clickTime + 30,
          "compound countdown duration keeps only upcoming reminder offsets");
    Check(countdown(L"60s后经理让我给她回电话") && rows.size() == 1 &&
          rows[0].title == L"给经理回电话" && rows[0].due == clickTime + 60,
          "short seconds unit and callback recipient");
    Check(countdown(L"再过 30 SEC 提醒我关火，5min后出门，1H 30 m 后开会，2d后提交") &&
          rows.size() == 4 && rows[0].title == L"关火" && rows[0].due == clickTime + 30 &&
          rows[1].due == clickTime + 300 && rows[2].due == clickTime + 5400 &&
          rows[3].due == clickTime + 172800, "case insensitive English countdown units");
    Check(countdown(L"1h30m后休息；2分钟15s后关火；60 seconds 后老师让我给同学打电话") &&
          rows.size() == 3 && rows[0].due == clickTime + 5400 && rows[1].due == clickTime + 135 &&
          rows[2].due == clickTime + 60 && rows[2].title == L"老师让我给同学打电话",
          "compact and mixed countdown units preserve explicit recipients");
    Check(!countdown(L"看60s视频") && !countdown(L"5ms后启动") && !countdown(L"再过5minutesX启动") &&
          !countdown(L"查看X60s后盖") && !countdown(L"-3s后提交"),
          "ignore durations without a cue, unknown units and product codes");
    Check(!countdown(L"看十分钟视频") && !countdown(L"再过0分钟交作业") &&
          !countdown(L"一分钟后提醒我") && !countdown(L"-5分钟后提交"),
          "reject ambiguous durations and missing countdown titles");
    std::vector<int> m;
    Check(ParseOffsets(L"1天，12h,30分钟 30m", m) && m == std::vector<int>({1440,720,30}) &&
          !ParseOffsets(L"-1h", m) && !ParseOffsets(L"1week", m), "custom offsets and validation");

    Task t;
    t.title = L"交报告";
    t.due = now + 2 * 86400;
    Arm(t, now);
    Check(!Pending(t, t.due - 86401).at, "no premature reminder");
    for (const int hours : {24, 12, 2, 1})
    {
        const auto at = t.due - hours * 3600;
        const auto e = Pending(t, at);
        Check(e.at == at && e.fullscreen == (hours <= 2), "default reminder boundary and display mode");
        t.delivered = e.at;
        Check(!Pending(t, at).at, "no duplicate after delivery");
    }
    t.delivered = 0;
    Check(Pending(t, t.due + 60).fullscreen && Pending(t, t.due + 60).at == t.due - 3600,
          "missed reminders coalesce and retain fullscreen priority past due");
    t.done = true;
    Check(!Pending(t, t.due).at, "completed tasks stay silent");
    t.done = false;
    t.due = Now() + 1800;
    Arm(t, Now());
    Check(Pending(t, Now()).fullscreen, "new urgent deadline is not silently skipped");

    const auto file = L"builds\\ddl-test-" + std::to_wstring(GetCurrentProcessId()) + L".tsv";
    const auto legacy = std::wstring(L"\xFEFF" L"DDL1\n") + std::to_wstring(t.due) +
                        L"\t123\t1\t1440\t60\t考试\n";
    HANDLE snapshot = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD bytes = 0;
    Check(snapshot != INVALID_HANDLE_VALUE &&
          WriteFile(snapshot, legacy.data(), static_cast<DWORD>(legacy.size() * sizeof(wchar_t)),
                    &bytes, nullptr) && CloseHandle(snapshot) && Load(file, rows) &&
          rows.size() == 1 && rows[0].priority == 3 && rows[0].delivered == 123 &&
          rows[0].done && rows[0].title == L"考试", "legacy tasks keep their state and get neutral priority");
    for (int level = 0; level <= 5; ++level)
    {
        rows[0].priority = level;
        Check(Save(file, rows) && Load(file, rows) && rows.front().priority == level,
              "priority survives snapshot round trip");
    }
    rows[0].priority = 6;
    Check(!Save(file, rows) && Load(file, rows) && rows.front().priority == 5,
          "invalid priority cannot overwrite the last good snapshot");
    Check(Save(file, {t}) && Load(file, rows) && rows.size() == 1 &&
          rows[0].title == t.title && rows[0].fullscreen == t.fullscreen,
          "deadline snapshot preserves unicode and offsets");
    Init(owner, file);
    Check(Tick(true, true).empty() && !AlertOpen(), "game defers alert");
    Shutdown();
    Init(owner, file);
    Tick(false, true);
    Check(AlertOpen(), "deferred alert opens on first non-game tick after restart");
    Tick(true, true);
    Check(!AlertOpen(), "a game hides unacknowledged alert");
    Tick(false, true);
    HWND alert = TestWindow(L"DynamicIslandDeadlineAlert");
    Check(alert && IsWindowVisible(alert), "fullscreen alert returns after leaving game");
    SendMessageW(alert, WM_CLOSE, 0, 0);
    Shutdown();
    Init(owner, file);
    Check(Tick(false, true).empty() && !AlertOpen(), "acknowledgement survives restart");
    Shutdown();

    t.due = Now() + 720 * 60;
    t.delivered = t.due - 86400;
    Check(Save(file, {t}), "store ordinary reminder");
    Init(owner, file);
    Check(Tick(false, false).empty() && !AlertOpen(), "busy toast slot defers normal notice");
    Shutdown();
    Init(owner, file);
    Check(Tick(false, true).find(t.title) != std::wstring::npos &&
          Tick(false, true).empty(), "normal reminder delivered once");
    Shutdown();
    DeleteFileW(file.c_str());

    const auto baseline = PrivateBytes();
    Init(owner, file);
    const auto idle = PrivateBytes();
    Show();
    HWND panel = TestWindow(L"DynamicIslandDeadlines");
    Check(panel && IsWindowVisible(panel), "deadline panel opens");
    const auto shown = PrivateBytes();
    auto visible = [&](int id) { return IsWindowVisible(GetDlgItem(panel, id)) != FALSE; };
    auto click = [&](int id) { SendDlgItemMessageW(panel, id, BM_CLICK, 0, 0); };
    auto listCount = [&]() { return SendDlgItemMessageW(panel, 100, LB_GETCOUNT, 0, 0); };
    auto rowClick = [&](int row, int side, bool dragOut = false) {
        HWND list = GetDlgItem(panel, 100);
        RECT rect{};
        SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect));
        const int x = side < 0 ? 12 : side > 0 ? rect.right - 12 : rect.right / 2;
        const LPARAM pt = MAKELPARAM(x, (rect.top + rect.bottom) / 2);
        SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, pt);
        SendMessageW(list, WM_LBUTTONUP, 0, dragOut ? MAKELPARAM(12, rect.bottom + 8) : pt);
    };
    const auto theme = g_settings.theme;
    g_settings.theme = ISLAND_THEME_DARK;
    RefreshTheme();
    const auto dark = panelui::Colors();
    g_settings.theme = ISLAND_THEME_LIGHT;
    RefreshTheme();
    const auto light = panelui::Colors();
    g_settings.theme = ISLAND_THEME_SYSTEM;
    RefreshTheme();
    Check(dark.bg != light.bg && dark.text != light.text &&
          panelui::Colors().bg == (IsSystemThemeLight() ? light.bg : dark.bg),
          "deadline controls follow dark, light and system modes");
    g_settings.theme = theme;
    RefreshTheme();
    Check(visible(101) && visible(102) && !visible(103) && !visible(111) && listCount() == 0,
          "home starts with no editor");
    auto openPicker = [&](int id) {
        HWND field = GetDlgItem(panel, id);
        SendMessageW(field, WM_LBUTTONDOWN, MK_LBUTTON, At(12, 12));
        SendMessageW(field, WM_LBUTTONUP, 0, At(12, 12));
        return TestWindow(L"DynamicIslandDeadlinePicker");
    };
    auto key = [&](int id, UINT vk) {
        MSG msg{};
        msg.hwnd = GetDlgItem(panel, id);
        msg.message = WM_KEYDOWN;
        msg.wParam = vk;
        return FilterMessage(msg);
    };
    auto choose = [](HWND popup, int x, int y, int dipWidth = 304) {
        RECT rect{};
        GetClientRect(popup, &rect);
        const auto point = MAKELPARAM(MulDiv(x, rect.right, dipWidth), MulDiv(y, rect.right, dipWidth));
        SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(popup, WM_LBUTTONUP, 0, point);
    };
    HWND menu = openPicker(90);
    COMBOBOXINFO info{sizeof(info)};
    Check(menu && IsWindowVisible(menu) && (GetWindowLongPtrW(menu, GWL_EXSTYLE) & WS_EX_LAYERED) &&
          GetComboBoxInfo(GetDlgItem(panel, 90), &info) && !IsWindowVisible(info.hwndList),
          "sort opens the themed menu without a native blue list");
    choose(menu, 54, 70, 158);
    Check(!IsWindow(menu) && SendDlgItemMessageW(panel, 90, CB_GETCURSEL, 0, 0) == 1,
          "clicking a menu item commits the sort mode");
    menu = openPicker(90);
    Check(key(90, VK_HOME) && key(90, VK_RETURN) && !IsWindow(menu) &&
          SendDlgItemMessageW(panel, 90, CB_GETCURSEL, 0, 0) == 0, "keyboard sort selection");
    menu = openPicker(90);
    MSG outside{};
    outside.hwnd = GetDlgItem(panel, 101);
    outside.message = WM_LBUTTONDOWN;
    Check(!FilterMessage(outside) && !IsWindow(menu), "outside click dismisses the popup and passes through");
    click(101);
    Check(visible(103) && !visible(101) && !visible(109), "new opens a blank editor");
    SetDlgItemTextW(panel, 103, L"我要手动测试");
    auto select = [&](int id, int value) { SendDlgItemMessageW(panel, id, CB_SETCURSEL, value, 0); };
    SYSTEMTIME picked{};
    Check(DateTime_GetSystemtime(GetDlgItem(panel, 104), &picked) == GDT_VALID &&
          SendDlgItemMessageW(panel, 118, CB_GETCOUNT, 0, 0) == 24 &&
          SendDlgItemMessageW(panel, 119, CB_GETCOUNT, 0, 0) == 60,
          "calendar and time dropdowns initialized");
    const auto originalDate = picked;
    SYSTEMTIME leap{2028, 1, 0, 31};
    DateTime_SetSystemtime(GetDlgItem(panel, 104), GDT_VALID, &leap);
    menu = openPicker(104);
    Check(menu && !DateTime_GetMonthCal(GetDlgItem(panel, 104)) && key(104, VK_NEXT) &&
          key(104, VK_RETURN) && !IsWindow(menu) &&
          DateTime_GetSystemtime(GetDlgItem(panel, 104), &picked) == GDT_VALID &&
          picked.wYear == 2028 && picked.wMonth == 2 && picked.wDay == 29,
          "custom calendar moves from January 31 to leap day");
    menu = openPicker(104);
    choose(menu, 264, 37);
    choose(menu, 80, 37);
    choose(menu, 68, 94);
    choose(menu, 228, 37);
    choose(menu, 188, 102);
    Check(!IsWindow(menu) && DateTime_GetSystemtime(GetDlgItem(panel, 104), &picked) == GDT_VALID &&
          picked.wYear == 2027 && picked.wMonth == 12 && picked.wDay == 3,
          "calendar month grid and arrows cross a year boundary");
    menu = openPicker(104);
    Check(key(104, VK_RIGHT) && key(104, VK_ESCAPE) && !IsWindow(menu) &&
          DateTime_GetSystemtime(GetDlgItem(panel, 104), &picked) == GDT_VALID && picked.wDay == 3,
          "Escape discards the uncommitted date");
    DateTime_SetSystemtime(GetDlgItem(panel, 104), GDT_VALID, &originalDate);
    menu = openPicker(119);
    Check(menu && key(119, VK_HOME) && key(119, VK_DOWN) && key(119, VK_RETURN) &&
          SendDlgItemMessageW(panel, 119, CB_GETCURSEL, 0, 0) == 1,
          "themed number menu accepts arrow keys");
    menu = openPicker(119);
    SendMessageW(menu, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    Check(key(119, VK_ESCAPE) && SendDlgItemMessageW(panel, 119, CB_GETCURSEL, 0, 0) == 1,
          "scrolling a number menu does not commit a value");
    menu = openPicker(104);
    choose(menu, 182, 37);
    SYSTEMTIME current{};
    GetLocalTime(&current);
    Check(!IsWindow(menu) && DateTime_GetSystemtime(GetDlgItem(panel, 104), &picked) == GDT_VALID &&
          picked.wYear == current.wYear && picked.wMonth == current.wMonth && picked.wDay == current.wDay,
          "today shortcut selects the local calendar day");
    DateTime_SetSystemtime(GetDlgItem(panel, 104), GDT_VALID, &originalDate);
    select(118, 15);
    select(119, 25);
    click(121); // remove the ordinary 12-hour reminder
    click(107); // full-screen choices
    Check(visible(124) && !visible(103), "custom reminder selector opens");
    select(126, 45);
    click(127);
    click(128);
    click(106);
    click(130); // discard a new preset
    click(113);
    click(108);
    Check(Load(file, rows) && rows.size() == 1 && rows.front().title == L"我要手动测试" &&
          visible(100) && listCount() == 1 && !visible(103), "manual save returns to pending list");
    Check(rows.front().priority == 3 && visible(90) && !visible(91) &&
          SendDlgItemMessageW(panel, 90, CB_GETCOUNT, 0, 0) == 4,
          "manual priority defaults to three and four sort modes are available");
    rowClick(0, 0);
    Check(visible(91) && visible(96) && !visible(90), "priority buttons are available in the editor");
    click(91);
    click(108);
    Check(Load(file, rows) && rows[0].priority == 0, "priority zero can be saved");
    Check(LocalTime(rows[0].due).substr(11) == L"15:25" &&
          rows[0].notice == std::vector<int>{1440} &&
          rows[0].fullscreen == std::vector<int>({120, 60, 45}),
          "time dropdowns, quick toggles, custom duration and cancellation persist correctly");
    rowClick(0, -1, true);
    Check(listCount() == 1 && !visible(103), "dragging out cancels the row action");
    rowClick(0, -1);
    Check(promptCount == 0 && listCount() == 0 && visible(99) &&
          Load(file, rows) && rows[0].done, "one click checks a task without confirmation");
    click(99);
    Check(listCount() == 1 && !visible(99) && Load(file, rows) && !rows[0].done,
          "undo completion restores pending item");
    rowClick(0, 1);
    Check(promptCount == 1 && listCount() == 1 && !visible(99) && !visible(103),
          "cancelled delete leaves the task intact");
    promptAnswer = IDOK;
    rowClick(0, 1);
    Check(promptCount == 2 && listCount() == 0 && visible(99) && Load(file, rows) && rows.empty(),
          "confirmed row delete persists");
    click(99);
    Check(Load(file, rows) && rows.size() == 1 && !rows[0].done && rows[0].priority == 0 &&
          rows[0].fullscreen == std::vector<int>({120, 60, 45}) &&
          LocalTime(rows[0].due).substr(11) == L"15:25",
          "undo deletion preserves time and custom reminders");
    rowClick(0, 0);
    Check(visible(109) && !visible(100), "opening an existing item shows completion action");
    promptAnswer = IDCANCEL;
    SetDlgItemTextW(panel, 103, L"暂未保存的修改");
    click(110);
    wchar_t draft[32]{};
    GetDlgItemTextW(panel, 103, draft, 32);
    Check(visible(103) && wcscmp(draft, L"暂未保存的修改") == 0 && themedButtons,
          "themed confirmation preserves editor draft on cancel");
    promptAnswer = IDOK;
    click(109);
    Check(Load(file, rows) && rows.front().done && listCount() == 0, "completion removes pending item");
    click(114);
    Check(listCount() == 1, "completed items can be viewed separately");
    rowClick(0, 1);
    click(99);
    Check(Load(file, rows) && rows.front().done && listCount() == 1,
          "undo archived deletion keeps completion state");
    rowClick(0, 0);
    click(109);
    Check(Load(file, rows) && !rows.front().done && listCount() == 1, "restore returns to pending list");
    auto extract = [&](const wchar_t* input) {
        click(102);
        SetDlgItemTextW(panel, 111, input);
        click(115);
        for (int i = 0; i < 250 && !IsWindowEnabled(GetDlgItem(panel, 115)); ++i)
        {
            Sleep(20);
            SendMessageW(panel, WM_TIMER, 1, 0);
        }
    };
    extract(L"明天下午三点我要开会，后天18:00我要交稿，后天18:00交稿");
    Check(Load(file, rows) && rows.size() == 3 && listCount() == 3 && !visible(111) &&
          rows[1].title == L"开会" && rows[2].title == L"交稿",
          "one confirmation extracts, deduplicates and saves multiple tasks");
    auto changeOrder = [&](int mode) {
        select(90, mode);
        SendMessageW(panel, WM_COMMAND, MAKEWPARAM(90, CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(GetDlgItem(panel, 90)));
        for (int i = 1; i < static_cast<int>(rows.size()); ++i)
        {
            const auto a = SendDlgItemMessageW(panel, 100, LB_GETITEMDATA, i - 1, 0);
            const auto b = SendDlgItemMessageW(panel, 100, LB_GETITEMDATA, i, 0);
            if (a < 0 || b < 0 || a == b ||
                TaskBefore(rows.at(b), rows.at(a), static_cast<SortMode>(mode), Now())) return false;
        }
        return true;
    };
    Check(changeOrder(1) && changeOrder(2) && changeOrder(3) && changeOrder(0),
          "all four ranking options update the real list");
    const auto firstIndex = SendDlgItemMessageW(panel, 100, LB_GETITEMDATA, 0, 0);
    rowClick(0, -1);
    Check(Load(file, rows) && rows[firstIndex].done && listCount() == 2,
          "row action targets the time-sorted item");
    rowClick(1, 1);
    click(129);
    Show();
    panel = TestWindow(L"DynamicIslandDeadlines");
    Check(visible(99) && listCount() == 1, "undo survives closing and reopening the panel");
    click(99);
    click(99);
    Check(Load(file, rows) && rows.size() == 3 && !rows[firstIndex].done &&
          rows[1].title == L"开会" && rows[2].title == L"交稿" && listCount() == 3,
          "undo restores multiple operations in order");
    extract(L"还要交作业");
    Check(visible(111) && GetWindowTextLengthW(GetDlgItem(panel, 111)) > 0 &&
          Load(file, rows) && rows.size() == 3, "missing dates preserve input and do not write");
    click(113);
    click(101);
    click(129);
    Check(!IsWindow(panel), "custom close button closes panel");
    Show();
    panel = TestWindow(L"DynamicIslandDeadlines");
    Check(visible(100) && listCount() == 3 && !visible(103), "reopening defaults to all pending tasks");
    extract(L"大后天交报告，明早八点看邮件，后天下午三点讨论");
    Check(listCount() == 6, "longer list scrolls");
    HWND taskList = GetDlgItem(panel, 100);
    auto topRow = [&]() { return SendMessageW(taskList, LB_GETTOPINDEX, 0, 0); };
    auto bounds = [&](int id) {
        RECT r{};
        GetWindowRect(GetDlgItem(panel, id), &r);
        MapWindowPoints(nullptr, panel, reinterpret_cast<POINT*>(&r), 2);
        return r;
    };
    RECT original{};
    GetClientRect(panel, &original);
    auto resize = [&](int dw, int dh) {
        SetWindowPos(panel, nullptr, 0, 0, original.right + dw, original.bottom + dh,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    };
    RECT frame{};
    GetWindowRect(panel, &frame);
    Check(SendMessageW(panel, WM_NCHITTEST, 0, MAKELPARAM(frame.right - 2, frame.top + 120)) == HTRIGHT &&
          SendMessageW(panel, WM_NCHITTEST, 0, MAKELPARAM(frame.left + 120, frame.top + 25)) == HTCAPTION,
          "resize edge and title drag area accept mouse input");
    const auto compact = bounds(100);
    const int rowPixels = static_cast<int>(SendMessageW(taskList, LB_GETITEMHEIGHT, 0, 0));
    Check(visible(98) && (GetWindowLongW(panel, GWL_STYLE) & WS_THICKFRAME) &&
          !(GetWindowLongW(taskList, GWL_STYLE) & WS_VSCROLL),
          "resizable panel replaces the native white scrollbar");
    // The panel must supply a complete frame, including children, without
    // relying on any pixels left behind by a prior page.
    auto frameMatches = [&](int id, COLORREF expected) {
        RECT client{};
        GetClientRect(panel, &client);
        HDC screen = GetDC(panel);
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, client.right, client.bottom);
        ReleaseDC(panel, screen);
        HGDIOBJ old = SelectObject(dc, bitmap);
        PatBlt(dc, 0, 0, client.right, client.bottom, BLACKNESS);
        SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const RECT field = bounds(id);
        const int x = field.left + (field.right - field.left) / 4;
        const int y = id == 100 ? field.top + rowPixels / 6 : (field.top + field.bottom) / 2;
        const bool matches = GetPixel(dc, 4, 4) == panelui::Colors().bg && GetPixel(dc, x, y) == expected;
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        return matches;
    };
    SendMessageW(taskList, WM_MOUSELEAVE, 0, 0);
    Check(frameMatches(100, panelui::Colors().surface), "single frame includes the task cards");
    ValidateRect(panel, nullptr);
    ValidateRect(taskList, nullptr);
    SendMessageW(taskList, WM_MOUSEMOVE, 0, MAKELPARAM(ScaleDip(100), rowPixels / 2));
    RECT dirty{};
    Check(GetUpdateRect(taskList, &dirty, FALSE) && dirty.bottom <= rowPixels &&
          !GetUpdateRect(panel, nullptr, FALSE) && frameMatches(100, panelui::Colors().hover),
          "hover invalidates one row and paints the highlighted card");
    ValidateRect(taskList, nullptr);
    SendMessageW(taskList, WM_MOUSEMOVE, 0, MAKELPARAM(ScaleDip(101), rowPixels / 2));
    Check(!GetUpdateRect(taskList, nullptr, FALSE), "moving within the same row does not repaint");
    SendMessageW(taskList, WM_MOUSELEAVE, 0, 0);
    SendMessageW(taskList, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA / 2), 0);
    SendMessageW(taskList, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA / 2), 0);
    Check(topRow() == 1, "wheel accumulates small trackpad deltas");
    SendMessageW(taskList, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    const auto gutter = compact.right + (original.right - compact.right) / 3;
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(gutter, compact.top + rowPixels / 2));
    SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(gutter, compact.bottom));
    SendMessageW(panel, WM_LBUTTONUP, 0, MAKELPARAM(gutter, compact.bottom));
    Check(topRow() == 2 && GetCapture() != panel && listCount() == 6,
          "dragging the thumb reaches the last row without activating it");
    RECT proposed = original;
    SendMessageW(panel, WM_SIZING, WMSZ_BOTTOMRIGHT, reinterpret_cast<LPARAM>(&proposed));
    for (int step = 0; step < 15; ++step) resize(step * 4, step * 3);
    resize(130, rowPixels * 3 + 9);
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    Check(GetWindowRgn(panel, region) == ERROR && frameMatches(100, panelui::Colors().surface),
          "live resize leaves corner clipping to the compositor and preserves the list");
    DeleteObject(region);
    const auto large = bounds(100);
    const auto itemHeight = SendMessageW(taskList, LB_GETITEMHEIGHT, 0, 0);
    Check(topRow() == 0 && large.right - large.left > compact.right - compact.left &&
          large.bottom - large.top >= itemHeight * 6 && (large.bottom - large.top) % itemHeight == 0 &&
          bounds(101).top > large.bottom, "resize exposes whole rows and keeps actions below the list");
    click(102);
    Check(frameMatches(115, panelui::Colors().mint), "fresh smart page frame includes its action button");
    std::wstring smartDraft;
    for (int i = 0; i < 60; ++i) smartDraft += L"待整理的通知\r\n";
    SetDlgItemTextW(panel, 111, smartDraft.c_str());
    const auto expanded = bounds(111);
    resize(0, 0);
    const auto compactInput = bounds(111);
    SendDlgItemMessageW(panel, 111, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    Check(expanded.bottom - expanded.top > compactInput.bottom - compactInput.top &&
          GetWindowTextLengthW(GetDlgItem(panel, 111)) == static_cast<int>(smartDraft.size()) &&
          SendDlgItemMessageW(panel, 111, EM_GETFIRSTVISIBLELINE, 0, 0) > 0,
          "smart input resizes, keeps its draft and scrolls");
    click(113);
    SendDlgItemMessageW(panel, 100, LB_SETTOPINDEX, 2, 0);
    const auto scrolled = SendDlgItemMessageW(panel, 100, LB_GETITEMDATA, 3, 0);
    Check(Load(file, rows) && scrolled >= 0 && scrolled < static_cast<LRESULT>(rows.size()),
          "scrolled row has a task");
    const auto deletedTitle = rows[scrolled].title;
    rowClick(3, 1);
    Check(Load(file, rows) && rows.size() == 5 && listCount() == 5, "delete after scrolling");
    for (const auto& item : rows)
        if (item.title == deletedTitle) Check(false, "wrong task after scrolling");
    click(99);
    Check(Load(file, rows) && rows.size() == 6 && listCount() == 6 &&
          SendDlgItemMessageW(panel, 100, LB_GETITEMDATA, 3, 0) == scrolled,
          "undo restores sorted order after scrolling");
    const auto confirmed = Now();
    extract(L"再过一分钟我要提交作业");
    Check(Load(file, rows) && rows.size() == 7 && rows.back().title == L"提交作业" &&
          rows.back().due >= confirmed + 60 && rows.back().due <= Now() + 60 &&
          rows.back().notice.empty() && rows.back().fullscreen == std::vector<int>{0},
          "real panel saves one minute countdown with no immediate reminder");
    const auto exactDue = rows.back().due;
    SendDlgItemMessageW(panel, 100, LB_SETTOPINDEX, 0, 0);
    rowClick(0, 0);
    click(96);
    SetDlgItemTextW(panel, 103, L"提交英语作业");
    click(108);
    Check(Load(file, rows) && rows.back().title == L"提交英语作业" && rows.back().due == exactDue && rows.back().priority == 5,
          "editing title keeps exact countdown seconds");
    Shutdown();
    std::printf("DDL private KiB baseline=%zu idle=%zu panel=%zu closed=%zu\n",
                baseline, idle, shown, PrivateBytes());
    DeleteFileW(file.c_str());

    HBITMAP bmp = CreateBitmap(32, 32, 1, 32, nullptr);
    std::string jpeg;
    const bool ok = PrepareImage({}, bmp, jpeg);
    DeleteObject(bmp);
    Check(ok && jpeg.size() > 2 && static_cast<unsigned char>(jpeg[0]) == 0xff &&
          static_cast<unsigned char>(jpeg[1]) == 0xd8, "clipboard bitmap encodes as bounded JPEG");
    AppSettings config;
    config.ddlApiBase = L"https://api.deepseek.com/";
    config.ddlModel = L" DeepSeek ";
    config.aiSummaryModel = L"DeepSeek";
    ValidateSettings(config);
    Check(config.ddlModel == L"deepseek-flash" && config.aiSummaryModel == L"DeepSeek",
          "DDL normalizes the official DeepSeek alias without changing meeting settings");
    Check(ResolveDeadlineModel(L"API.DeepSeek.com/v1", L"deepseek") == L"deepseek-flash" &&
          ResolveDeadlineModel(config.ddlApiBase, L" deepseek-v4-pro ") == L"deepseek-v4-pro" &&
          ResolveDeadlineModel(config.ddlApiBase, L"").empty(),
          "DeepSeek accepts a bare host and keeps explicit model IDs");
    Check(ResolveDeadlineModel(L"https://api.deepseek.com.example.invalid/v1", L"DeepSeek") == L"DeepSeek" &&
          ResolveDeadlineModel(L"http://127.0.0.1:8000/v1", L"DeepSeek") == L"DeepSeek",
          "custom deployments keep their own model names");
    std::wstring result;
    Check(!RequestDeadlineChat({L"https://example.invalid/v1", {}, {}, L"test"},
          LocalTime(now), L"test", jpeg, result, error) && !error.empty(),
          "missing cloud key rejected before network access");
}

void TestLayout()
{
    Check(EnumDisplayMonitors(nullptr, nullptr, CheckMonitor, 0) != FALSE,
          "checked all connected monitors");
    ClearCustomPosition();
    const RECT work = GetIslandWorkArea();
    g_settings.position = ISLAND_POS_CUSTOM;
    g_settings.customX = work.right - 1;
    g_settings.customY = work.bottom - 1;
    IslandOverlayState overlays;
    overlays.featureSlotCount = 3;
    overlays.toastVisible = true;
    const float circles[] = {1.0f, 1.0f};
    const auto cluster = ComputeIslandClusterGeometry(1, 0, circles, 1, true, overlays);
    Check(cluster.featureRow.bottom < cluster.capsule.top &&
          cluster.featureSlots[2].bottom <= cluster.featureRow.bottom &&
          cluster.tooltip.bottom < cluster.capsule.top &&
          cluster.toast.bottom < cluster.capsule.top,
          "bottom edge keeps controls and tips above the capsule");
    Check(cluster.subIslands[1].right <= work.right && cluster.toast.right <= work.right,
          "right edge keeps circles and toast on screen");
    ClearCustomPosition();
}

void TestRecordingDialog(HWND owner)
{
    int result = 0;
    ShowRecordingDurationDialog(owner, [](int seconds, void* output) {
        *static_cast<int*>(output) = seconds;
    }, &result);
    const HWND dialog = TestWindow(L"DynamicIslandRecordingDialogClass");
    Check(dialog != nullptr, "duration dialog created");
    Click(dialog, 188, 268); // minute label selects the column
    SendMessageW(dialog, WM_KEYDOWN, VK_UP, 0);
    SendMessageW(dialog, WM_LBUTTONDOWN, MK_LBUTTON, At(188, 190));
    SetCapture(owner); // another window interrupts the drag
    ReleaseCapture();
    SendMessageW(dialog, WM_MOUSEMOVE, 0, At(188, 146));
    SendMessageW(dialog, WM_KEYDOWN, VK_RETURN, 0);
    Check(result == 3660, "unit click and lost capture preserve the selected duration");
}

void TestTimers(HWND owner)
{
    InitTimerWindow(owner);
    ShowTimerWindow(owner);
    const HWND panel = TestWindow(L"DynamicIslandTimerWindow");
    Check(panel && IsTimerWindowOpen(), "timer panel created");
    Click(panel, 130, 339); // stopwatch start
    Check(!IsTimerWindowOpen(), "start collapses stopwatch");
    const HWND mini = TestWindow(L"DynamicIslandTimerMini", L"Timer Stopwatch");
    Check(mini && IsWindowVisible(mini), "stopwatch mini visible");
    ShowTimerWindow(owner);
    Click(panel, 230, 77); // countdown tab
    for (int i = 0; i < 5; ++i)
        Click(panel, 184, 246); // 05 -> 00 minutes
    Click(panel, 130, 339);
    Check(IsTimerWindowOpen(), "zero duration cannot start");
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, At(284, 286));
    SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, At(284, 287));
    SendMessageW(panel, WM_LBUTTONUP, 0, At(284, 287));
    g_settings.position = ISLAND_POS_RIGHT;
    Click(panel, 130, 339);
    const HWND countdown = TestWindow(L"DynamicIslandTimerMini", L"Timer Countdown");
    Check(!IsTimerWindowOpen() && countdown && IsWindowVisible(countdown),
          "a one-pixel movement still selects one second");
    RECT miniRect = {};
    GetWindowRect(countdown, &miniRect);
    Check(miniRect.right - ScaleDip(10) <= GetIslandRestingCapsuleRect().left,
          "both minis move left at the right edge");
    ShowTimerWindow(owner);
    RECT panelRect = {};
    GetWindowRect(panel, &panelRect);
    Check(panelRect.right == GetIslandWorkArea().right, "reopening follows the moved island");

    // No message pump during the sleep. The pause click arrives after the
    // deadline, before the next WM_TIMER, and must still finish exactly once.
    Sleep(1050);
    Click(panel, 130, 339);
    MSG msg = {};
    Check(PeekMessageW(&msg, owner, kMsgTimerFinished, kMsgTimerFinished, PM_REMOVE) &&
          !PeekMessageW(&msg, owner, kMsgTimerFinished, kMsgTimerFinished, PM_REMOVE),
          "pause at the deadline delivers exactly one completion");
    Click(panel, 130, 339); // run again
    Check(!IsTimerWindowOpen(), "restart collapses the panel");
    const ULONGLONG deadline = GetTickCount64() + 3000;
    bool finished = false;
    while (!finished && GetTickCount64() < deadline)
    {
        if (PeekMessageW(&msg, panel, WM_TIMER, WM_TIMER, PM_REMOVE))
            DispatchMessageW(&msg);
        finished = PeekMessageW(&msg, owner, kMsgTimerFinished, kMsgTimerFinished, PM_REMOVE) != FALSE;
        Sleep(10);
    }
    Check(finished, "hidden countdown completes via Win32 timer");
    ShutdownTimerWindow();
    Check(!IsWindow(panel) && !IsWindow(mini) && !IsWindow(countdown),
          "timer shutdown destroys all windows");
}
} // namespace

int main()
{
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Check(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok, "GDI+ startup");
    HWND owner = CreateWindowExW(0, L"STATIC", L"Test owner", WS_POPUP,
                                 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(owner != nullptr, "test owner created");
    InitIslandLayout(owner);
    InitIslandAnimation(owner);
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HHOOK hook = SetWindowsHookExW(WH_CBT, PositionTestWindow, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "test windows positioned outside desktop");
    TestDeadlines(owner);
    UnhookWindowsHookEx(hook);
    TestLayout();
    TestRecordingDialog(owner);
    TestTimers(owner);
    DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}
