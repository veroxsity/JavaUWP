#pragma once
#include <array>
#include <string>
#include <vector>
#include <algorithm>

namespace bandit {
enum Page { Home, Activity, Style, Storage, Downloads, Transfer, Welcome, Switcher };
enum Tile { Play, Mods, Files, Settings, News, Network, Logout, Stats, Looks, Space, Recent1, Recent2, Recent3 };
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
    unsigned long long openedAt = 0;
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
inline unsigned Accent(int index, unsigned fallback) {
    constexpr unsigned colors[] = {0, 0xFFB468, 0x7FE1B3, 0x87C2FF, 0xC2AAFF, 0xFF879B, 0xFFDB70};
    return index > 0 && index < 7 ? colors[index] : fallback;
}
inline std::wstring Rate(int limit) {
    return std::to_wstring(1 << (std::clamp(limit, 1, 7) - 1)) + L" MB/s";
}
inline int MoveHome(int item, int dx, int dy, int recent) {
    const int grid[][4] = {{News, Settings, Logout, -1}, {Play, Mods, Files, Recent1}, {Stats, Looks, Space, Network}};
    if (item >= Recent1) {
        if (dx)
            return Files;
        if (dy < 0)
            return item == Recent1 ? Logout : item - 1;
        return item + 1 < Recent1 + recent ? item + 1 : Network;
    }
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 4; ++x) {
            if (grid[y][x] != item)
                continue;
            int row = (y + dy + 3) % 3, count = row == 2 || (row == 1 && recent) ? 4 : 3;
            int col = dx ? (x + dx + count) % count : (std::min)(x, count - 1);
            return grid[row][col];
        }
    return Play;
}
}
