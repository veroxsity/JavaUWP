#pragma once

class LauncherMouse {
public:
    LauncherMouse();
    ~LauncherMouse();

    bool Available() const { return available_; }
    bool Visible() const { return available_ && connected_ && seeded_; }
    float X() const { return x_; }
    float Y() const { return y_; }

    void Update(float renderWidth, float renderHeight);
    bool TakeClick();
    float TakeWheel();

private:
    void PushHostState(float renderWidth, float renderHeight);

    void* module_ = nullptr;
    void* pollProc_ = nullptr;
    void* activityProc_ = nullptr;
    void* setHostProc_ = nullptr;
    bool available_ = false;
    bool connected_ = false;
    bool seeded_ = false;
    float x_ = 0.0f;
    float y_ = 0.0f;
    bool prevLeftDown_ = false;
    bool clickLatched_ = false;
    float wheel_ = 0.0f;
};

LauncherMouse& LauncherMouseInstance();

namespace launchhit {
constexpr int kNone = -1;
constexpr int kBack = 1;
constexpr int kTarget = 2;
constexpr int kSearch = 3;
constexpr int kDetailInstall = 4;
constexpr int kProfilePlay = 10;
constexpr int kProfileDelete = 11;
constexpr int kProfileController = 12;
constexpr int kProfileBackup = 13;
constexpr int kProfileExport = 14;
constexpr int kProfileDuplicate = 15;
constexpr int kTabBase = 100;
constexpr int kCrashButtonBase = 300;
constexpr int kChangelogButtonBase = 350;
constexpr int kSettingsRowBase = 400;
constexpr int kSourceBase = 500;
constexpr int kCardBase = 1000;
constexpr int kTargetItemBase = 100000;
constexpr int kProfileGridBase = 200000;
constexpr int kOfflineAccountSelect = 600;
constexpr int kOfflineAccountCreate = 601;
constexpr int kOfflineAccountUseMsa = 602;
constexpr int kOfflineAccountConfirmCreate = 603;
constexpr int kOfflineAccountDelete = 604;
}

