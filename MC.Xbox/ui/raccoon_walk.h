#pragma once

#include <cwctype>
#include <string>

namespace raccoon_walk {

constexpr int kFrameW = 450;
constexpr int kFrameH = 188;
constexpr int kCellW = kFrameW + 2;
constexpr int kCellH = kFrameH + 2;
constexpr int kFrames = 28;
constexpr int kColumns = 7;
constexpr int kFramesPerSecond = 30;

constexpr int kStepPx = 4;
constexpr float kGroundPx = 178.0f;

struct Frame {
    float sourceX = 0.0f;
    float sourceY = 0.0f;
    float left = 0.0f;
    float top = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    bool done = true;
};

inline Frame At(unsigned long long elapsedMs, float viewW, float viewH, float groundY) {
    Frame f;
    const float scale = viewH / 1080.0f;
    f.width = kFrameW * scale;
    f.height = kFrameH * scale;
    const unsigned long long step = elapsedMs * kFramesPerSecond / 1000;
    const int index = static_cast<int>(step % kFrames);
    f.sourceX = static_cast<float>((index % kColumns) * kCellW + 1);
    f.sourceY = static_cast<float>((index / kColumns) * kCellH + 1);
    f.left = -f.width + static_cast<float>(step) * kStepPx * scale;
    f.top = groundY - kGroundPx * scale;
    f.done = f.left >= viewW;
    return f;
}

inline bool Walking(unsigned long long startedAt, unsigned long long now, float viewW, float viewH) {
    if (startedAt == 0 || now < startedAt) return false;
    return !At(now - startedAt, viewW, viewH, 0.0f).done;
}

inline bool IsCallWord(const std::wstring& query) {
    std::wstring q;
    for (wchar_t c : query) {
        if (std::iswspace(c)) {
            if (!q.empty() && q.back() != L' ') q.push_back(L' ');
        } else {
            q.push_back(static_cast<wchar_t>(std::towlower(c)));
        }
    }
    while (!q.empty() && q.back() == L' ') q.pop_back();
    return q == L"raccoon" || q == L"racoon" || q == L"trash panda";
}

}
