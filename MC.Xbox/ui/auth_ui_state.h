#pragma once

#include <algorithm>
#include <cwctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include "mod_types.h"
#include "profiles.h"
#include "qr_code.h"

constexpr int kModsTargetRowsVisible = 10;

#include "dashboard.h"
constexpr int kMainMenuItems = bandit::RowLength * 2;

struct AuthUiState {
    bandit::Dashboard hub;
    std::wstring title;
    std::wstring userCode;
    std::wstring verificationUri;
    std::wstring status;
    std::wstring detail;
    int secondsRemaining = 0;
    bool isError = false;
    bool showDeviceCode = true;
    bool showMainMenu = false;
    bool showRemoteFiles = false;
    bool showModsPage = false;
    int selectedMenuIndex = 0;
    int selectedModsTab = 0;
    ModSource modsSource = ModSource::Modrinth;
    int modsHoverSource = -1;
    int selectedModIndex = 0;
    int modsFocus = 0;
    int modsScrollRow = 0;
    int modsHoverTab = -1;
    int modsTotalHits = 0;
    bool modsExhausted = false;
    bool modsSearchEditing = false;
    std::wstring modsSearchQuery;
    bool modsDetailOpen = false;
    ModCard modsDetailCard;
    std::wstring modsDetailBody;
    std::wstring modsDetailMeta;
    std::vector<std::pair<UINT32, UINT32>> modsDetailBold;
    std::vector<std::pair<UINT32, UINT32>> modsDetailHead;
    bool modsDetailLoading = false;
    int modsDetailScroll = 0;
    unsigned modsDetailReqId = 0;
    bool modsCompatWarn = false;
    bool modsCompatAcked = false;
    std::wstring modsCompatNote;
    std::wstring activeProfileName;
    std::wstring activeProfileId;
    std::vector<LaunchTarget> modsTargets;
    std::wstring modsBrowseTargetId;
    bool modsTargetOpen = false;
    int modsTargetScroll = 0;
    int modsTargetSel = 0;
    bool modsProfileOpen = false;
    std::wstring modsProfileId;
    std::wstring modsProfileName;
    std::wstring modsProfileTargetText;
    bool modsProfileBuiltin = false;
    bool modsProfileControllerModEnabled = true;
    std::vector<std::wstring> modsProfileMods;
    // parallel to modsProfileMods, true when that jar sits in disabled-mods
    std::vector<bool> modsProfileModOff;
    std::map<std::wstring, ProfileModInfo> modsProfileInfo;
    std::vector<int> modsProfileShown;
    std::wstring modsProfileQuery;
    bool modsProfileSearchEditing = false;
    bool modsProfileChecking = false;
    int modsProfileScroll = 0;
    int modsProfileFocus = 0;
    int modsProfileRailSel = 0;
    int modsProfileSel = 0;
    bool modsRenaming = false;
    std::wstring modsRenameText;
    std::vector<ModCard> modsCards;
    float animation = 0.0f;
    float progress = -1.0f;
    QrMatrix qr;
    bool showLaunchLog = false;
    std::wstring launchLogText;

    bool showCrashScreen = false;
    std::wstring crashHeadline;
    std::wstring crashSuspectLine;
    std::wstring crashTrace;
    std::wstring crashConsentPayload;
    bool crashDetailsOpen = false;
    int crashDetailScroll = 0;
    bool crashAskConsent = false;
    int crashSelected = 0;
    int crashButtonCount = 0;
    std::wstring crashFootnote;

    bool showChangelog = false;
    // the same screen doubles as the new version notice, which adds a QR code and two buttons
    bool changelogOffer = false;
    std::wstring changelogHeadline;
    std::wstring changelogSub;
    std::wstring changelogBody;
    std::vector<std::pair<UINT32, UINT32>> changelogBold;
    std::vector<std::pair<UINT32, UINT32>> changelogHead;
    int changelogScroll = 0;
    int changelogSelected = 0;
    std::wstring changelogUrl;
    bool updateAvailable = false;
    unsigned long long storageUsedBytes = 0;
    unsigned long long storageTotalBytes = 0;
    unsigned long long raccoonStartedAt = 0;

    bool showSettings = false;
    bool settingsUpdateCheckOn = true;
    std::wstring settingsLanguageName;
    std::wstring settingsThemeName;
    int settingsSelected = 0;
    int settingsMenuMouseSpeed = 100;
    int settingsGameMouseSpeed = 100;
    bool settingsReportingOn = false;
    bool settingsConfigured = false;
    std::wstring settingsInstallId;
    std::wstring settingsNote;
    ModSource settingsModSource = ModSource::Modrinth;
    std::wstring settingsCurseForgeKeyHint;

    bool showWipeConfirm = false;
    int wipeStage = 0;
    int wipeSelected = 0;
    unsigned long long wipeBytes = 0;
};

namespace profilefocus {
constexpr int kRail = 0;
constexpr int kSearch = 1;
constexpr int kGrid = 2;
}

enum class ProfileAction { Play, Update, Controller, Rename, Duplicate, Backup, Export, Delete };

inline std::vector<ProfileAction> ProfileActions(const AuthUiState& state) {
    if (state.modsProfileBuiltin) return { ProfileAction::Play };
    std::vector<ProfileAction> actions = { ProfileAction::Play };
    if (!state.modsProfileMods.empty()) actions.push_back(ProfileAction::Update);
    actions.insert(actions.end(), {
        ProfileAction::Controller, ProfileAction::Rename, ProfileAction::Duplicate,
        ProfileAction::Backup, ProfileAction::Export, ProfileAction::Delete });
    return actions;
}

inline const ProfileModInfo* ProfileModInfoAt(const AuthUiState& state, size_t mod) {
    if (mod >= state.modsProfileMods.size()) return nullptr;
    const auto found = state.modsProfileInfo.find(state.modsProfileMods[mod]);
    return found == state.modsProfileInfo.end() ? nullptr : &found->second;
}

inline std::wstring ProfileModTitle(const AuthUiState& state, size_t mod) {
    const ProfileModInfo* info = ProfileModInfoAt(state, mod);
    if (info && !info->name.empty()) return info->name;
    if (mod >= state.modsProfileMods.size()) return L"";
    std::wstring name = state.modsProfileMods[mod];
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".jar") == 0) name.resize(name.size() - 4);
    return name;
}

inline bool ProfileModOff(const AuthUiState& state, size_t mod) {
    return mod < state.modsProfileModOff.size() && state.modsProfileModOff[mod];
}

inline bool ProfileModHasUpdate(const AuthUiState& state, size_t mod) {
    const ProfileModInfo* info = ProfileModInfoAt(state, mod);
    return info && !info->updateVersionId.empty();
}

inline int ProfileUpdateCount(const AuthUiState& state) {
    int count = 0;
    for (size_t i = 0; i < state.modsProfileMods.size(); ++i) {
        if (ProfileModHasUpdate(state, i)) ++count;
    }
    return count;
}

inline int ProfileSelectedMod(const AuthUiState& state) {
    if (state.modsProfileSel < 0 || state.modsProfileSel >= static_cast<int>(state.modsProfileShown.size())) return -1;
    return state.modsProfileShown[static_cast<size_t>(state.modsProfileSel)];
}

inline std::wstring LowerText(std::wstring text) {
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
}

inline void RebuildProfileShown(AuthUiState& state) {
    const int selected = ProfileSelectedMod(state);
    const std::wstring selectedJar = selected >= 0 ? state.modsProfileMods[static_cast<size_t>(selected)] : L"";
    const std::wstring query = LowerText(state.modsProfileQuery);
    std::vector<std::pair<std::wstring, int>> shown;
    for (size_t i = 0; i < state.modsProfileMods.size(); ++i) {
        const std::wstring title = ProfileModTitle(state, i);
        if (!query.empty()) {
            const ProfileModInfo* info = ProfileModInfoAt(state, i);
            std::wstring haystack = title + L" " + state.modsProfileMods[i];
            if (info) haystack += L" " + info->description;
            if (LowerText(haystack).find(query) == std::wstring::npos) continue;
        }
        shown.emplace_back(LowerText(title), static_cast<int>(i));
    }
    std::stable_sort(shown.begin(), shown.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    state.modsProfileShown.clear();
    for (const auto& entry : shown) state.modsProfileShown.push_back(entry.second);
    state.modsProfileSel = 0;
    for (size_t i = 0; i < state.modsProfileShown.size(); ++i) {
        if (!selectedJar.empty() && state.modsProfileMods[static_cast<size_t>(state.modsProfileShown[i])] == selectedJar) {
            state.modsProfileSel = static_cast<int>(i);
            break;
        }
    }
}
