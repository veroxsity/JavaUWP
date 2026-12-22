#pragma once
#include <array>
#include <string>
#include <vector>
#include <algorithm>

namespace bandit {
enum Page { Home, Activity, Style, Storage, Downloads, Transfer, Welcome, Switcher };
enum Tile { Play, Mods, Stats, Files, News, Looks, Network, Space, Settings, Logout };
constexpr int RowLength = 5;
constexpr int HomeTabHit = 9200;
constexpr int ManageTabHit = 9201;
struct Entry {
    std::wstring id, name, target;
    unsigned launches = 0;
    unsigned long long seconds = 0;
    long long last = 0;
};
struct Dashboard {
    Page page = Home;
    int focus = 0;
    std::wstring background, avatar, user, profile, version, note, theme, code;
    std::vector<Entry> recent, profiles;
    std::wstring nextFile, newest;
    std::vector<std::wstring> history;
    unsigned long long seconds = 0, launches = 0;
    std::array<unsigned, 7> week{};
    int weekday = 0;
    std::array<unsigned long long, 5> sizes{};
    bool scanning = false, paused = false;
    int confirm = -1;
    int blur = 0, accent = 0, wallpaper = 0, dim = 1, compact = 0, limit = 0, workers = 6;
    unsigned long long speed = 0, remaining = 0;
    unsigned pending = 0;
    std::vector<unsigned long long> samples;
};
inline std::wstring Duration(unsigned long long seconds) {
    return std::to_wstring(seconds / 3600) + L"h " + std::to_wstring(seconds / 60 % 60) + L"m";
}
constexpr unsigned long long MinutesFrom = 90;
inline unsigned Accent(int index, unsigned fallback, unsigned background) {
    constexpr unsigned colors[] = {0, 0xFFB468, 0x7FE1B3, 0x87C2FF, 0xC2AAFF, 0xFF879B, 0xFFDB70};
    if (index < 1 || index > 6)
        return fallback;
    const unsigned color = colors[index];
    const unsigned brightness = ((background >> 16 & 255) * 299 + (background >> 8 & 255) * 587 + (background & 255) * 114) / 1000;
    if (brightness < 128)
        return color;
    auto darker = [&](int shift) { return (color >> shift & 255) * 45 / 100 << shift; };
    return darker(16) | darker(8) | darker(0);
}
inline std::wstring Rate(int limit) {
    return std::to_wstring(1 << (std::clamp(limit, 1, 7) - 1)) + L" MB/s";
}
inline int MoveHome(int item, int dx, int dy) {
    if (dx)
        return item < RowLength ? Looks : Play;
    int start = item < RowLength ? 0 : RowLength;
    return std::clamp(item + dy, start, start + RowLength - 1);
}

struct PadRepeat {
    int held = 0;
    unsigned long long due = 0;
    int Step(int direction, unsigned long long now) {
        if (!direction) {
            held = 0;
            return 0;
        }
        if (direction != held) {
            held = direction;
            due = now + 400;
            return direction;
        }
        if (now < due)
            return 0;
        due = now + 155;
        return direction;
    }
};
}
