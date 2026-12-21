// Exercise real Win32 controls without starting the app, loading user settings,
// registering a tray icon, requesting notification access or recording audio.
#include <windows.h>
#include <gdiplus.h>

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
    TestLayout();
    TestRecordingDialog(owner);
    TestTimers(owner);
    DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    return 0;
}
