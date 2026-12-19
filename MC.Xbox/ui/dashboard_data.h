#pragma once
#include "dashboard.h"
#include "download_budget.h"
#include "launcher_common.h"
#include "profiles.h"
#include "themes.h"
#include <sstream>
#include <map>
#include <ctime>
#include <thread>
#include <mutex>
#include <condition_variable>

namespace bandit {
inline std::wstring Read(const std::wstring& path) {
    std::vector<unsigned char> bytes;
    if (!ReadBinaryFileLimited(path, bytes, 256 * 1024) || bytes.empty())
        return {};
    bytes.push_back(0);
    return a2w(reinterpret_cast<const char*>(bytes.data()));
}
inline bool Save(const std::wstring& path, const std::wstring& value) {
    return WriteTextFile(path, value);
}
inline std::wstring Data(const std::wstring& root, const wchar_t* file) {
    return AppStateDir(root) + L"\\" + file;
}
inline int Day(int& weekday) {
    SYSTEMTIME date{};
    GetLocalTime(&date);
    weekday = date.wDayOfWeek;
    FILETIME ft{};
    SystemTimeToFileTime(&date, &ft);
    return int(((static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 864000000000ull);
}
struct Ledger {
    std::map<std::wstring, Entry> sessions;
    std::map<int, unsigned> days;
    std::wstring path;
    explicit Ledger(const std::wstring& root) : path(Data(root, L"activity.tsv")) {
        std::wistringstream src(Read(path));
        std::wstring line;
        while (std::getline(src, line)) {
            std::wistringstream in(line);
            wchar_t kind = 0;
            in >> kind;
            Entry e;
            int day = 0;
            unsigned amount = 0;
            if (kind == L'P' && in >> e.launches >> e.seconds >> e.last && in.get() == L'\t' &&
                std::getline(in, e.id) && !e.id.empty())
                sessions[e.id] = e;
            if (kind == L'D' && in >> day >> amount)
                days[day] = amount;
        }
    }
    void Flush() {
        std::wostringstream out;
        int weekday = 0, today = Day(weekday);
        for (auto& p : sessions)
            out << L"P " << p.second.launches << L' ' << p.second.seconds << L' ' << p.second.last << L'\t' << p.first
                << L'\n';
        for (auto& pair : days)
            if (pair.first >= today - 6 && pair.first <= today)
                out << L"D " << pair.first << L' ' << pair.second << L'\n';
        if (!Save(path, out.str()))
            WriteLog(L"Could not save activity");
    }
};
class PlayClock {
    std::mutex mutex_;
    bool suspended_ = false;
    ULONGLONG since_ = 0, excluded_ = 0;
public:
    void Suspend(bool value, ULONGLONG tick = GetTickCount64()) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (suspended_ == value) return;
        if (value) since_ = tick;
        else excluded_ += tick - since_;
        suspended_ = value;
    }
    ULONGLONG Now() {
        std::lock_guard<std::mutex> guard(mutex_);
        return (suspended_ ? since_ : GetTickCount64()) - excluded_;
    }
};
inline PlayClock playClock;
class Session {
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::thread thread_;

  public:
    Session(const std::wstring& root, const std::wstring& id)
        : thread_([this, root, id] {
              if (id.empty() || id.find_first_of(L"\r\n\t") != std::wstring::npos)
                  return;
              Ledger log(root);
              auto& e = log.sessions[id];
              ++e.launches;
              e.last = std::time(nullptr);
              log.Flush();
              auto start = playClock.Now();
              std::unique_lock<std::mutex> lock(mutex_);
              do {
                  wake_.wait_for(lock, std::chrono::seconds(10), [this] { return stop_; });
                  auto now = playClock.Now();
                  unsigned elapsed = unsigned((std::min)(now - start, 30000ull) / 1000);
                  int weekday = 0;
                  log.days[Day(weekday)] += elapsed;
                  e.seconds += elapsed;
                  start = now - ((now-start)%1000);
                  if (elapsed) log.Flush();
              } while (!stop_);
          }) {}
    ~Session() {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
};
inline void SetHomeImages(Dashboard& h, const std::wstring& root) {
    auto folder = root + L"\\themes\\";
    auto image = [&](const wchar_t* kind, const wchar_t* fallback) {
        auto path = folder + kind + L"-" + SafeFileName(h.profile) + L".png";
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            path = folder + fallback;
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring{} : path;
    };
    h.background = image(L"banner", L"background.png");
    h.avatar = image(L"avatar", L"avatar.png");
}
inline void LoadActivity(Dashboard& h, const std::wstring& root) {
    Ledger log(root);
    h.seconds = h.launches = 0;
    h.recent.clear();
    h.profiles.clear();
    int today = Day(h.weekday);
    for (int i = 0; i < 7; ++i)
        h.week[i] = log.days[today + i - 6];
    for (auto& pair : log.sessions) {
        h.seconds += pair.second.seconds;
        h.launches += pair.second.launches;
    }
    h.profile.clear();
    h.version.clear();
    auto active = GetActiveProfileId(root);
    for (const auto& p : LoadProfiles(root)) {
        auto it = log.sessions.find(p.id);
        auto target = TargetProfileText(ResolveProfileTarget(root, p));
        h.profiles.push_back({p.id, p.name, target});
        if (p.id == active) {
            h.profile = p.name;
            h.version = target;
        }
        if (it != log.sessions.end()) {
            auto entry = it->second;
            entry.name = p.name;
            entry.target = target;
            std::time_t when = entry.last;
            std::tm local{};
            if (when > 0 && localtime_s(&local, &when) == 0) {
                wchar_t date[24];
                wcsftime(date, 24, L"%d %b", &local);
                entry.target = std::wstring(date) + L"   /   " + target;
            }
            h.recent.push_back(entry);
        }
    }
    SetHomeImages(h, root);
    std::sort(h.recent.begin(), h.recent.end(), [](const Entry& a, const Entry& b) { return a.last > b.last; });
}
inline std::wstring Code(const Dashboard& h) {
    return L"BL1-" + themes::CurrentId() + L"-" + std::to_wstring(h.accent) + std::to_wstring(h.wallpaper) +
           std::to_wstring(h.dim) + std::to_wstring(h.compact) + std::to_wstring(h.blur);
}
inline bool Apply(Dashboard& h, const std::wstring& code, bool import) {
    if (code.size() < 11 || code.substr(0, 4) != L"BL1-" || code[code.size() - 6] != L'-')
        return false;
    auto theme = code.substr(4, code.size() - 10);
    auto digits = code.substr(code.size() - 5);
    if (digits.find_first_not_of(L"0123456789") != std::wstring::npos || digits[0] > '6' || digits[1] > '4' ||
        digits[2] > '5' || digits[3] > '1' || digits[4] > '4')
        return false;
    if (import) {
        auto all = themes::Themes();
        if (std::none_of(all.begin(), all.end(), [&](auto& t) { return t.id == theme; }) || !themes::SetTheme(theme))
            return false;
    }
    h.accent = digits[0] - '0';
    h.wallpaper = digits[1] - '0';
    h.dim = digits[2] - '0';
    h.compact = digits[3] - '0';
    h.blur = digits[4] - '0';
    return true;
}
inline void LoadOptions(Dashboard& h, const std::wstring& root) {
    std::wistringstream in(Read(Data(root, L"dashboard.txt")));
    std::wstring line;
    std::getline(in, line);
    Apply(h, line, false);
    int limit = 0, workers = 6;
    if (in >> limit >> workers && limit >= 0 && limit <= 7 && workers >= 1 && workers <= 8) {
        h.limit = limit;
        h.workers = workers;
    }
    downloads.Configure(h.limit);
    h.theme = themes::CurrentName();
    h.code = Code(h);
    h.history.clear();
    std::wistringstream transfers(Read(Data(root, L"transfers.txt")));
    while (h.history.size() < 6 && std::getline(transfers, line))
        if (!line.empty())
            h.history.push_back(line);
}
inline bool SaveOptions(Dashboard& h, const std::wstring& root) {
    downloads.Configure(h.limit);
    h.theme = themes::CurrentName();
    h.code = Code(h);
    return Save(Data(root, L"dashboard.txt"),
                h.code + L"\n" + std::to_wstring(h.limit) + L" " + std::to_wstring(h.workers));
}
inline void RecordTransfer(Dashboard& h, const std::wstring& root, const std::wstring& version,
                           unsigned long long bytes) {
    SYSTEMTIME date{};
    GetLocalTime(&date);
    wchar_t stamp[64];
    swprintf_s(stamp, L"%04u-%02u-%02u   /   ", date.wYear, date.wMonth, date.wDay);
    std::wstring result = stamp + version + L"   /   " + std::to_wstring((bytes + 1048575) / 1048576) + L" MB\n";
    for (size_t i = 0; i < h.history.size() && i < 5; ++i)
        result += h.history[i] + L"\n";
    Save(Data(root, L"transfers.txt"), result);
}
}
