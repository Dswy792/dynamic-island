// Exercise real Win32 controls without starting the app, loading user settings,
// registering a tray icon, requesting notification access or recording audio.
#include <windows.h>
#include <gdiplus.h>
#include <psapi.h>
#include "deadlines.h"
#include "deadline_input.h"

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

void TestDeadlines(HWND owner)
{
    using namespace ddl;
    const auto now = ParseTime(L"2026-12-31 15:00");
    Check(now && LocalTime(now) == L"2026-12-31 15:00" && !ParseTime(L"2026-02-29 13:00") &&
          !ParseTime(L"2026-12-30 24:00"), "local calendar round trip and invalid dates");
    std::wstring error;
    std::vector<Task> rows;
    const auto parsed = ExtractLocal(L"明天下午3点交报告，后天18:30做展示\n下周一交稿", now);
    Check(ParseRows(parsed, rows, error) && rows.size() == 3 &&
          rows[0].due == ParseTime(L"2027-01-01 15:00") && rows[0].title == L"交报告" &&
          rows[1].due == ParseTime(L"2027-01-02 18:30") &&
          rows[2].due == ParseTime(L"2027-01-04 23:59"), "offline multi-task extraction across year end");
    Check(!ParseRows(L"2027-02-01 12:00 | A\ninvalid", rows, error) && rows.empty(),
          "invalid preview rejects the entire import");
    Check(ParseRows(ExtractLocal(L"明天下午两点半前发初稿", now), rows, error) &&
          rows[0].due == ParseTime(L"2027-01-01 14:30") && rows[0].title == L"发初稿",
          "Chinese clock numerals and half hours");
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
    SetDlgItemTextW(panel, 103, L"手动测试");
    SetDlgItemTextW(panel, 104, LocalTime(Now() + 172800).c_str());
    SendDlgItemMessageW(panel, 108, BM_CLICK, 0, 0);
    Check(Load(file, rows) && rows.size() == 1 && rows.front().title == L"手动测试",
          "manual editor creates a persisted task");
    SendDlgItemMessageW(panel, 109, BM_CLICK, 0, 0);
    Check(Load(file, rows) && rows.front().done, "mark complete persists");
    SendDlgItemMessageW(panel, 102, BM_CLICK, 0, 0);
    SetDlgItemTextW(panel, 116, (LocalTime(Now() + 86400) + L" | 批量任务\r\n" +
        LocalTime(Now() + 86400) + L" | 第二项").c_str());
    SendDlgItemMessageW(panel, 117, BM_CLICK, 0, 0);
    Check(Load(file, rows) && rows.size() == 3, "batch import adds multiple tasks");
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
    TestDeadlines(owner);
    TestLayout();
    TestRecordingDialog(owner);
    TestTimers(owner);
    DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}
