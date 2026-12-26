#include "deadlines.h"

#include <algorithm>
#include <cwctype>
#include <sstream>
#include <string_view>
#include <regex>

namespace ddl
{
namespace
{
constexpr Time ticks = 10000000;
constexpr size_t maxTasks = 1000;
std::wstring Trim(const std::wstring& s)
{
    const auto first = s.find_first_not_of(L" \r\n\t　");
    return first == s.npos ? L"" : s.substr(first, s.find_last_not_of(L" \r\n\t　") - first + 1);
}

Time Seconds(FILETIME ft)
{
    return ((static_cast<Time>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / ticks;
}

SYSTEMTIME Local(Time t)
{
    SYSTEMTIME utc{}, local{};
    const auto value = static_cast<ULONGLONG>(t) * ticks;
    const FILETIME ft{static_cast<DWORD>(value), static_cast<DWORD>(value >> 32)};
    if (FileTimeToSystemTime(&ft, &utc))
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    return local;
}

std::wstring Stamp(int year, int month, int day, int hour, int minute)
{
    wchar_t text[48]{};
    swprintf_s(text, L"%04d-%02d-%02d %02d:%02d", year, month, day, hour, minute);
    return text;
}

bool Number(const std::wstring& s, Time& n)
{
    if (s.empty() || s.size() > 12 || s.find_first_not_of(L"0123456789") != s.npos)
        return false;
    n = _wtoi64(s.c_str());
    return true;
}

int ClockNumber(const std::wstring& value)
{
    if (value.empty()) return 0;
    if (iswdigit(value.front())) return _wtoi(value.c_str());
    int n = 0;
    for (auto c : value)
    {
        if (c == L'十') n = n ? n * 10 : 10;
        else n += c == L'两' ? 2 : static_cast<int>(std::wstring_view(L"零一二三四五六七八九").find(c));
    }
    return n;
}

// Require a countdown cue, so e.g. “看十分钟视频” is not a deadline.
// Keep the duration separate from calendar timestamps to avoid minute
// rounding, including when a countdown crosses midnight.
struct Countdown
{
    size_t start = 0, length = 0;
    Time seconds = 0;
};

Countdown FindCountdown(const std::wstring& text, const std::wregex& pattern)
{
    auto unit = [](const std::wstring& word) -> int {
        const auto initial = towlower(word.front());
        if (word == L"天" || initial == L'd') return 86400;
        if (word == L"小时" || word == L"钟头" || initial == L'h') return 3600;
        if (word == L"刻钟") return 900;
        if (initial == L'分' || initial == L'm') return 60;
        return 1;
    };
    for (std::wsregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it)
    {
        const auto& m = *it;
        if (!m[1].matched && !m[7].matched) continue;
        const auto pos = static_cast<size_t>(m.position());
        if (pos && !m[1].matched)
        {
            const auto prev = text[pos - 1];
            if (iswdigit(prev) || prev == L'.' || prev == L'-') continue;
            // Avoid the numeric tail of a model name such as X60s.
            if (iswdigit(text[pos]) && (prev == L'_' || (prev <= 127 && iswalpha(prev)))) continue;
        }
        const auto size = unit(m.str(4));
        const bool half = m.str(2) == L"半";
        Time delay = half ? size / 2 : ClockNumber(m.str(2)) * Time(size);
        if (m[3].matched)
        {
            if (half || size < 3600) continue;
            delay += size / 2;
        }
        if (m[5].matched)
        {
            const auto smaller = unit(m.str(6));
            if (smaller >= size) continue;
            delay += ClockNumber(m.str(5)) * Time(smaller);
        }
        return {pos, static_cast<size_t>(m.length()), delay};
    }
    return {};
}

// Only smart imports pass through this boundary. Manual titles and saved
// tasks must be kept verbatim, including quoted or embedded “我要”.
std::wstring CleanExtractedTitle(std::wstring_view title)
{
    constexpr std::wstring_view separators = L" \r\n\t　，,、:：。！!";
    const auto last = title.find_last_not_of(separators);
    if (last == title.npos) return {};
    title = title.substr(0, last + 1);
    constexpr std::wstring_view prefixes[] = {
        L"请提醒我", L"请帮我", L"请记得", L"提醒我", L"帮我", L"我需要", L"我要", L"我得", L"记得"
    };
    for (;;)
    {
        const auto first = title.find_first_not_of(separators);
        if (first == title.npos) return {};
        title.remove_prefix(first);
        if (title.substr(0, 3) == L"我要求" || title.substr(0, 3) == L"我要的") break;
        const auto it = std::find_if(std::begin(prefixes), std::end(prefixes),
            [title](std::wstring_view word) { return title.substr(0, word.size()) == word; });
        if (it == std::end(prefixes)) break;
        title.remove_prefix(it->size());
    }
    // Resolve a callback only for a known role and an unambiguous request.
    // Keep explicit recipients, quotes and longer instructions intact.
    constexpr std::wstring_view roles[] = {
        L"老师", L"导师", L"教授", L"同学", L"同事", L"经理", L"老板", L"领导", L"爸爸", L"妈妈"
    };
    for (const auto role : roles)
    {
        if (title.substr(0, role.size()) != role) continue;
        const auto request = title.substr(role.size());
        const auto verb = request.substr(0, 2);
        if (verb != L"让我" && verb != L"叫我" && verb != L"请我" && verb != L"要我") break;
        if (request.substr(2, 2) != L"给他" && request.substr(2, 2) != L"给她") break;
        const auto action = request.substr(4);
        if (action == L"打电话" || action == L"回电话" || action == L"打个电话" || action == L"回个电话")
            return L"给" + std::wstring(role) + std::wstring(action);
        break;
    }
    return std::wstring(title);
}

// Strip the time preposition only when attached to a time expression.
// This keeps the first character of titles such as “在线交作业” intact.
void EraseTime(std::wstring& line, size_t pos, size_t length)
{
    const auto end = pos + length;
    if (pos && line[pos - 1] == L'在')
    {
        --pos;
        if (pos == 1 && line.front() == L'请') --pos;
    }
    size_t after = end;
    if (line.compare(end, 2, L"之前") == 0) after += 2;
    else if (end < line.size() && line[end] == L'前' &&
             line.compare(end, 2, L"前往") != 0 && line.compare(end, 2, L"前端") != 0) ++after;
    line.erase(pos, after - pos);
}
}

Time Now()
{
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return Seconds(ft);
}

std::wstring LocalTime(Time t)
{
    const auto dt = Local(t);
    return Stamp(dt.wYear, dt.wMonth, dt.wDay, dt.wHour, dt.wMinute);
}

Time ParseTime(const std::wstring& text)
{
    SYSTEMTIME wall{}, utc{};
    FILETIME ft{};
    if (text.size() != 16 ||
        swscanf_s(text.c_str(), L"%4hu-%2hu-%2hu %2hu:%2hu", &wall.wYear,
                  &wall.wMonth, &wall.wDay, &wall.wHour, &wall.wMinute) != 5 ||
        wall.wYear < 1970 || wall.wYear > 9999 || !SystemTimeToFileTime(&wall, &ft) ||
        !TzSpecificLocalTimeToSystemTime(nullptr, &wall, &utc) ||
        !SystemTimeToFileTime(&utc, &ft))
        return 0;
    const Time value = Seconds(ft);
    // Reject invalid dates and local clock times skipped by daylight saving.
    return LocalTime(value) == text ? value : 0;
}

std::wstring Remaining(Time seconds)
{
    if (seconds == 0)
        return L"现在截止";
    if (seconds > 0 && seconds < 60)
        return L"还剩 " + std::to_wstring(seconds) + L"秒";
    Time minutes = (std::abs(seconds) + 59) / 60;
    std::wstring s = seconds < 0 ? L"已逾期 " : L"还剩 ";
    if (minutes >= 1440)
        s += std::to_wstring(minutes / 1440) + L"天";
    if (minutes / 60 % 24)
        s += std::to_wstring(minutes / 60 % 24) + L"小时";
    if (minutes < 1440 && minutes % 60)
        s += std::to_wstring(minutes % 60) + L"分钟";
    return s;
}

std::wstring FormatOffsets(const std::vector<int>& minutes)
{
    std::wstring s;
    for (int m : minutes)
    {
        if (!s.empty()) s += L", ";
        if (m == 0) s += L"0m";
        else if (m % 1440 == 0) s += std::to_wstring(m / 1440) + L"d";
        else if (m % 60 == 0) s += std::to_wstring(m / 60) + L"h";
        else s += std::to_wstring(m) + L"m";
    }
    return s;
}

bool ParseOffsets(std::wstring text, std::vector<int>& minutes)
{
    minutes.clear();
    const bool disabled = Trim(text).empty();
    for (auto& c : text)
        if (c == L',' || c == L'，' || c == L'、' || c == L';' || c == L'；') c = L' ';
    std::wistringstream stream(text);
    std::wstring token;
    while (stream >> token)
    {
        auto pos = token.find_first_not_of(L"0123456789");
        Time value;
        if (!Number(token.substr(0, pos), value)) return false;
        const std::wstring unit = pos == token.npos ? L"" : token.substr(pos);
        if (unit == L"d" || unit == L"D" || unit == L"天") value *= 1440;
        else if (unit == L"h" || unit == L"H" || unit == L"小时") value *= 60;
        else if (unit != L"m" && unit != L"M" && unit != L"分钟" && unit != L"分" && !unit.empty())
            return false;
        if (value > 525600 || minutes.size() >= 16) return false;
        minutes.push_back(static_cast<int>(value));
    }
    std::sort(minutes.rbegin(), minutes.rend());
    minutes.erase(std::unique(minutes.begin(), minutes.end()), minutes.end());
    return !minutes.empty() || disabled;
}

bool ValidTask(const Task& task)
{
    return task.priority >= 0 && task.priority <= 5 &&
           task.due > 0 && task.due < 265046774400LL && task.delivered >= 0 &&
           task.delivered <= task.due && !Trim(task.title).empty() &&
           task.title.size() <= 150 && task.title.find_first_of(L"\t\r\n") == std::wstring::npos &&
           task.title.find(L'\0') == std::wstring::npos &&
           (!task.notice.empty() || !task.fullscreen.empty());
}

bool TaskBefore(const Task& a, const Task& b, SortMode mode, Time now)
{
    if (mode == SortMode::Balanced)
    {
        // Hyperbolic discount: 1.6^priority / (1 + hoursLeft / 6).
        // Scale by 5^5 and cross multiply for exact ties. ValidTask bounds
        // the product below 9e15. Overdue items get no extra age bonus.
        constexpr Time weights[] = {3125, 5000, 8000, 12800, 20480, 32768};
        const auto delay = [now](Time due) { return 21600 + std::max<Time>(0, due - now); };
        const auto left = weights[a.priority] * delay(b.due);
        const auto right = weights[b.priority] * delay(a.due);
        if (left != right) return left > right;
    }
    if (mode == SortMode::Remaining)
    {
        // Show live countdowns first, then the most recently missed items.
        if ((a.due < now) != (b.due < now)) return a.due >= now;
        if (a.due < now && a.due != b.due) return a.due > b.due;
    }
    if (mode == SortMode::Priority && a.priority != b.priority) return a.priority > b.priority;
    if (a.due != b.due) return a.due < b.due;
    return a.priority > b.priority;
}

void Arm(Task& task, Time now)
{
    // Skip past notice times on creation, but immediately flag a task already
    // inside its urgent window. Acknowledging this does not consume later alerts.
    task.delivered = std::min(task.due, now - 1);
    for (int minutes : task.fullscreen)
    {
        const Time at = task.due - minutes * 60LL;
        if (at <= now && task.due > now)
            task.delivered = std::min(task.delivered, at - 1);
    }
}

Event Pending(const Task& task, Time now)
{
    Event result;
    if (task.done) return result;
    for (bool full : {false, true})
        for (int minutes : (full ? task.fullscreen : task.notice))
        {
            const Time at = task.due - minutes * 60LL;
            if (at > task.delivered && at <= now)
            {
                result.at = std::max(result.at, at);
                result.fullscreen |= full;
            }
        }
    return result;
}

namespace
{
int SmartPriority(std::wstring& title)
{
    // Both model output ("P5 | title") and an explicit user level take
    // precedence over lightweight local rules. Never rewrite manual edits.
    if (title.size() >= 3 && (title.front() == L'P' || title.front() == L'p') &&
        title[1] >= L'0' && title[1] <= L'5')
    {
        const auto sep = title.find_first_not_of(L" \t", 2);
        if (sep != title.npos && title[sep] == L'|')
        {
            const int level = title[1] - L'0';
            title = Trim(title.substr(sep + 1));
            return level;
        }
    }
    const auto marker = title.find(L"优先级");
    if (marker != title.npos)
    {
        const auto digit = title.find_first_not_of(L"为是:： ", marker + 3);
        if (digit != title.npos && title[digit] >= L'0' && title[digit] <= L'5' &&
            (digit + 1 == title.size() || !iswdigit(title[digit + 1])))
        {
            const int level = title[digit] - L'0';
            title.erase(marker, digit + 1 - marker);
            return level;
        }
    }
    const auto has = [&](std::initializer_list<const wchar_t*> words) {
        for (const auto word : words)
            if (title.find(word) != title.npos) return true;
        return false;
    };
    if (has({L"可忽略", L"有空再", L"可做可不做", L"最低优先"})) return 0;
    if (has({L"考试", L"期末考", L"期中考", L"答辩", L"面试", L"非常重要", L"紧急", L"最高优先"})) return 5;
    if (has({L"重要", L"交作业", L"提交作业", L"交报告", L"提交报告", L"缴费", L"复诊", L"报名"})) return 4;
    if (has({L"睡觉", L"午睡", L"休息", L"放松", L"娱乐"})) return 1;
    if (has({L"取快递", L"买菜", L"打扫", L"散步", L"洗衣服"})) return 2;
    return defaultPriority;
}
}

bool ParseRows(const std::wstring& rows, std::vector<Task>& tasks, std::wstring& error,
               Time reference)
{
    tasks.clear();
    std::wistringstream stream(rows);
    std::wstring row;
    int line = 0;
    while (std::getline(stream, row))
    {
        ++line;
        row = Trim(row);
        if (row.empty()) continue;
        Task t;
        if (row.front() == L'+')
        {
            const auto separator = row.find(L's');
            Time seconds = 0;
            if (separator != row.npos && Number(row.substr(1, separator-1), seconds) &&
                seconds > 0 && seconds <= 365 * 86400LL)
            {
                const auto rest = Trim(row.substr(separator + 1));
                if (!rest.empty() && rest.front() == L'|') t.title = Trim(rest.substr(1));
                t.due = reference + seconds;
                // A countdown should ring at zero, never on creation for
                // warning offsets already reached before it was requested.
                for (auto offsets : {&t.notice, &t.fullscreen})
                    offsets->erase(std::remove_if(offsets->begin(), offsets->end(),
                        [seconds](int minutes) { return minutes * 60LL >= seconds; }), offsets->end());
                t.fullscreen.push_back(0);
            }
        }
        else if (row.size() > 16)
        {
            t.due = ParseTime(row.substr(0, 16));
            t.title = Trim(row.substr(16));
            if (!t.title.empty() && t.title.front() == L'|') t.title = Trim(t.title.substr(1));
        }
        t.priority = SmartPriority(t.title);
        t.title = CleanExtractedTitle(t.title);
        if (!ValidTask(t) || tasks.size() >= maxTasks)
        {
            error = L"请核对第 " + std::to_wstring(line) + L" 行，格式为 2027-03-01 18:00 | 标题";
            tasks.clear();
            return false;
        }
        tasks.push_back(std::move(t));
    }
    if (tasks.empty()) error = L"没有可添加的任务";
    return !tasks.empty();
}

// Offline parser for short Chinese notices. Keep it lazy so the clock alone
// does not compile patterns or start OCR.
std::wstring ExtractLocal(const std::wstring& input, Time now)
{
    const std::wregex date(LR"((今天|今日|明天|明日|后天|大后天)|((?:下|本|这)?(?:周|星期)([一二三四五六日天]))|(?:([0-9]{4})[ ]{0,2}[-年./·][ ]{0,2})?([0-9]{1,2})[ ]{0,2}[-月./·][ ]{0,2}([0-9]{1,2})[日号]?)");
    const std::wregex clock(LR"((凌晨|早上|上午|中午|下午|晚上|晚|早)?\s{0,3}([0-9]{1,2}|[零一二两三四五六七八九十]{1,3})(?:[:：]([0-9]{1,2})|[点时]([0-9]{1,2}|[零一二两三四五六七八九十]{1,3}|半)?分?))");
    const std::wstring units =
        LR"((小时|钟头|分钟|分|秒钟|秒|天|刻钟|(?:seconds?|secs?|s|minutes?|mins?|m|hours?|hrs?|h|days?|d)(?![a-z_])))";
    const std::wregex countdown(
        LR"((再过|过|还有|倒计时)?[ \t]{0,2}([0-9]{1,6}|[零一二两三四五六七八九十]{1,3}|半)[ \t]{0,2}个?(半)?)" + units +
        LR"((?:[ \t]{0,2}([0-9]{1,2}|[零一二两三四五六七八九十]{1,3})[ \t]{0,2})" + units +
        LR"()?[ \t]{0,2}(之后|以后|后|内)?)", std::regex_constants::icase);
    const auto today = Local(now);
    std::wstring source = input;
    for (auto& c : source)
    {
        if (c == L'；' || c == L';' || c == L'。') c = L'\n';
        if (c >= L'０' && c <= L'９') c = L'0' + (c - L'０');
    }
    source = std::regex_replace(source, std::wregex(L"(今|明|后)(早|晚)"), L"$1天$2");
    // A second date after a space can also start a new task.
    size_t previousEnd = source.npos;
    for (std::wsregex_iterator it(source.begin(), source.end(), date), end; it != end; ++it)
    {
        const auto pos = static_cast<size_t>(it->position());
        if (pos > previousEnd && source[pos - 1] == L' ' &&
            source.find_first_of(L"\n，,、", previousEnd) >= pos)
            source[pos - 1] = L'，';
        previousEnd = pos + it->length();
    }
    // Separate dated clauses and carry a shared date to the next explicit
    // time in the same sentence, e.g. 明早九点开会，下午三点交稿.
    std::wstring normalized, sharedDate;
    bool hasClock = false, hasCountdown = false;
    for (size_t start = 0; start < source.size();)
    {
        const auto end = source.find_first_of(L"\n，,、", start);
        const auto clause = source.substr(start, end - start);
        std::wsmatch match;
        const bool dated = std::regex_search(clause, match, date);
        const bool relative = FindCountdown(clause, countdown).length != 0;
        const bool timed = std::regex_search(clause, clock);
        if ((!sharedDate.empty() || hasCountdown) && (dated || relative || (timed && hasClock)))
        {
            normalized.back() = L'\n';
            if (!dated && !relative) normalized += sharedDate + L" ";
        }
        normalized += clause;
        if (relative || dated)
        {
            hasCountdown = relative;
            sharedDate = relative ? L"" : match.str();
        }
        hasClock = !hasCountdown && (timed || (!dated && hasClock));
        if (end == source.npos) break;
        normalized += source[end];
        if (source[end] == L'\n')
        {
            sharedDate.clear();
            hasClock = hasCountdown = false;
        }
        start = end + 1;
    }
    std::wistringstream lines(normalized);
    std::wstring line, output;
    while (std::getline(lines, line))
    {
        const auto timer = FindCountdown(line, countdown);
        if (timer.length)
        {
            EraseTime(line, timer.start, timer.length);
            std::replace(line.begin(), line.end(), L'\t', L' ');
            const auto title = Trim(line);
            if (timer.seconds <= 0 || title.empty() || title.size() > 150) return {};
            output += L"+" + std::to_wstring(timer.seconds) + L"s | " + title + L"\r\n";
            continue;
        }
        std::wsmatch d, c;
        if (!std::regex_search(line, d, date)) continue;
        int year = today.wYear, month = today.wMonth, day = today.wDay;
        bool implicitYear = false;
        if (d[1].matched || d[2].matched)
        {
            int shift = 0;
            const auto word = d.str();
            if (d[1].matched)
                shift = word[0] == L'明' ? 1 : word == L"大后天" ? 3 : word == L"后天" ? 2 : 0;
            else
            {
                const auto weekday = std::wstring(L"一二三四五六日天").find(d.str(3));
                shift = std::min<int>(6, static_cast<int>(weekday)) - (today.wDayOfWeek + 6) % 7;
                if (word[0] == L'下' || (shift < 0 && word[0] != L'本' && word[0] != L'这'))
                    shift += 7;
            }
            const auto target = Local(ParseTime(Stamp(year, month, day, 12, 0)) + shift * 86400LL);
            year = target.wYear;
            month = target.wMonth;
            day = target.wDay;
        }
        else
        {
            implicitYear = !d[4].matched;
            if (!implicitYear) year = _wtoi(d.str(4).c_str());
            month = _wtoi(d.str(5).c_str());
            day = _wtoi(d.str(6).c_str());
        }
        EraseTime(line, d.position(), d.length());
        int hour = 23, minute = 59;
        if (std::regex_search(line, c, clock))
        {
            hour = ClockNumber(c.str(2));
            minute = c[3].matched ? _wtoi(c.str(3).c_str()) :
                     c.str(4) == L"半" ? 30 : ClockNumber(c.str(4));
            const auto period = c.str(1);
            if (hour < 12 && (period == L"下午" || period == L"晚上" || period == L"晚" ||
                              (period == L"中午" && hour < 6))) hour += 12;
            if (hour == 12 && period == L"凌晨") hour = 0;
            EraseTime(line, c.position(), c.length());
        }
        if (implicitYear && (month < today.wMonth || (month == today.wMonth && day < today.wDay)))
            ++year;
        const auto stamp = Stamp(year, month, day, hour, minute);
        line = Trim(line);
        const auto first = line.find_first_not_of(L" ：:，,|、-\t");
        if (first == line.npos) continue;
        line = line.substr(first);
        if (line.size() > 150) return {};
        std::replace(line.begin(), line.end(), L'\t', L' ');
        output += stamp + L" | " + Trim(line) + L"\r\n";
    }
    return output;
}

// One bounded UTF-16 file, replaced only after the new snapshot is flushed.
// No database service or open file handle while idle.
bool Save(const std::wstring& path, const std::vector<Task>& tasks)
{
    if (path.empty() || tasks.size() > maxTasks) return false;
    std::wstring data = L"\xFEFF" L"DDL2\n";
    for (const auto& t : tasks)
    {
        if (!ValidTask(t)) return false;
        data += std::to_wstring(t.due) + L"\t" + std::to_wstring(t.delivered) + L"\t" +
                (t.done ? L"1\t" : L"0\t") + FormatOffsets(t.notice) + L"\t" +
                FormatOffsets(t.fullscreen) + L"\t" + std::to_wstring(t.priority) + L"\t" + t.title + L"\n";
    }
    const std::wstring temp = path + L".tmp";
    HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD bytes = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    const bool ok = WriteFile(f, data.data(), bytes, &written, nullptr) &&
                    bytes == written && FlushFileBuffers(f);
    CloseHandle(f);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool Load(const std::wstring& path, std::vector<Task>& tasks)
{
    if (path.empty()) return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 || size.QuadPart > 2 * 1024 * 1024 ||
        size.LowPart % 2 != 0)
    {
        CloseHandle(f);
        return false;
    }
    std::wstring data(size.LowPart / 2, L'\0');
    DWORD read = 0;
    const bool ok = ReadFile(f, data.data(), size.LowPart, &read, nullptr) && read == size.LowPart;
    CloseHandle(f);
    if (!ok || data.back() != L'\n') return false;
    std::wistringstream lines(data);
    std::wstring line;
    if (!std::getline(lines, line)) return false;
    const bool legacy = line == L"\xFEFF" L"DDL1";
    if (!legacy && line != L"\xFEFF" L"DDL2") return false;
    std::vector<Task> loaded;
    while (std::getline(lines, line))
    {
        Task t;
        std::wistringstream fields(line);
        std::wstring v[6];
        for (auto& item : v)
            if (!std::getline(fields, item, L'\t')) return false;
        if (legacy) t.title = v[5];
        else
        {
            if (v[5].size() != 1 || v[5][0] < L'0' || v[5][0] > L'5' ||
                !std::getline(fields, t.title, L'\t')) return false;
            t.priority = v[5][0] - L'0';
        }
        t.done = v[2] == L"1";
        if (!fields.eof() || !Number(v[0], t.due) || !Number(v[1], t.delivered) ||
            (!t.done && v[2] != L"0") || !ParseOffsets(v[3], t.notice) ||
            !ParseOffsets(v[4], t.fullscreen) || !ValidTask(t) || loaded.size() >= maxTasks)
            return false;
        loaded.push_back(std::move(t));
    }
    tasks.swap(loaded);
    return true;
}
}
