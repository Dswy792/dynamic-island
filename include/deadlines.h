#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace ddl
{
using Time = int64_t; // UTC seconds since the FILETIME epoch
constexpr int defaultPriority = 3;
enum class SortMode { Balanced, Priority, Deadline, Remaining };

struct Task
{
    std::wstring title;
    Time due = 0;
    std::vector<int> notice{1440, 720};
    std::vector<int> fullscreen{120, 60};
    Time delivered = 0;
    bool done = false;
    int priority = defaultPriority; // 0 (lowest) to 5 (highest)
};

struct Event
{
    Time at = 0;
    bool fullscreen = false;
};

Time Now();
std::wstring LocalTime(Time time);
Time ParseTime(const std::wstring& text);
std::wstring Remaining(Time seconds);
std::wstring FormatOffsets(const std::vector<int>& minutes);
bool ParseOffsets(std::wstring text, std::vector<int>& minutes);
bool ValidTask(const Task& task);
bool TaskBefore(const Task& a, const Task& b, SortMode mode, Time now);
void Arm(Task& task, Time now);
Event Pending(const Task& task, Time now);
std::wstring ExtractLocal(const std::wstring& input, Time now);
bool ParseRows(const std::wstring& rows, std::vector<Task>& tasks, std::wstring& error,
               Time reference = Now());
bool Load(const std::wstring& path, std::vector<Task>& tasks);
bool Save(const std::wstring& path, const std::vector<Task>& tasks);

void Init(HWND owner, const std::wstring& testPath = {});
void Show();
void RefreshTheme();
void Shutdown();
bool FilterMessage(MSG& msg);
bool AlertOpen();
// Return a regular island toast only when its display slot is available.
std::wstring Tick(bool game, bool toastAvailable);
}
