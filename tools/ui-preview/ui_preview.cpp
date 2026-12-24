#include "auth_screen.h"
#include "dashboard_data.h"
#include "i18n.h"

#include <objbase.h>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

// the real one pumps the CoreWindow and lives in launcher_ui.cpp. offscreen Render returns before calling it
void ProcessAuthUiEvents() {}

namespace {

struct Scene {
    std::wstring name;
    std::function<AuthUiState()> build;
};

ModCard Card(ContentKind kind, const wchar_t* title, const wchar_t* description, const wchar_t* status) {
    ModCard card;
    card.kind = kind;
    card.projectId = title;
    card.title = title;
    card.description = description;
    card.status = status;
    return card;
}

ModCard BanditPackCard() {
    ModCard card = Card(ContentKind::Modpack, L"Bandit Pack",
        L"Minecraft 1.21.11 set up to run smoothly on Xbox, with the Bandit Launcher server ready in Multiplayer.",
        L"Made for Xbox  -  14 mods");
    card.projectId = L"__bandit_pack__";
    card.iconPath = GetExecutableDir() + L"\\Assets\\Square150x150Logo.png";
    return card;
}

std::vector<ModCard> CardsFor(int tab) {
    switch (tab) {
    case modstab::kProfiles:
        return {
            Card(ContentKind::Mod, L"+ New profile", L"Create 1.21.11 Fabric profile", L""),
            Card(ContentKind::Mod, L"Survival", L"1.21.11 Fabric - 12 mods", L"\u25CF Playing this"),
            Card(ContentKind::Mod, L"Vanilla", L"1.21.11 Fabric - Pure vanilla, no mods", L""),
        };
    case modstab::kRecommended:
        return {
            BanditPackCard(),
            Card(ContentKind::Mod, L"Sodium", L"The fastest rendering optimization mod", L"60113002 downloads"),
            Card(ContentKind::Mod, L"FerriteCore", L"Memory usage optimizations", L"40118210 downloads"),
            Card(ContentKind::Mod, L"Mod Menu", L"Adds a mod menu to view the list of mods", L"38810220 downloads"),
        };
    case modstab::kModpacks:
        return {
            BanditPackCard(),
            Card(ContentKind::Modpack, L"Fabulously Optimized", L"Improved performance and graphics with a vanilla feel", L"9120334 downloads"),
            Card(ContentKind::Modpack, L"Simply Optimized", L"The simple, light optimization pack", L"2110440 downloads"),
        };
    case modstab::kResourcePacks:
        return {
            Card(ContentKind::ResourcePack, L"Fresh Animations", L"Entity animations that bring the world to life", L"6213904 downloads"),
            Card(ContentKind::ResourcePack, L"Stay True", L"A vanilla friendly texture overhaul with a little extra", L"1843002 downloads"),
            Card(ContentKind::ResourcePack, L"A Long Pack Name That Has To Wrap Or Clip In The Card", L"Checks how a long title and a long description behave when both run past the edge of the card", L"12 downloads"),
        };
    case modstab::kShaders:
        return {
            Card(ContentKind::Shader, L"Complementary Reimagined", L"Vanilla inspired shaders with plenty of options", L"8801233 downloads"),
            Card(ContentKind::Shader, L"BSL Shaders", L"Bright and smooth lighting", L"7421988 downloads"),
        };
    default:
        return {
            Card(ContentKind::Mod, L"Sodium", L"The fastest rendering optimization mod", L"60113002 downloads"),
            Card(ContentKind::Mod, L"Iris Shaders", L"Shader support that works with Sodium", L"41022331 downloads"),
            Card(ContentKind::Mod, L"Mod Menu", L"Adds a mod menu to view the list of mods", L"38810220 downloads"),
            Card(ContentKind::Mod, L"Fabric API", L"Core API library for the Fabric toolchain", L"91200500 downloads"),
        };
    }
}

LaunchTarget Target(const wchar_t* mc, const wchar_t* loader, const wchar_t* loaderVersion) {
    LaunchTarget target;
    target.minecraftVersion = mc;
    target.loader = loader;
    target.loaderVersion = loaderVersion;
    target.targetId = std::wstring(mc) + L"-" + loader + L"-" + loaderVersion;
    target.displayName = std::wstring(mc) + L" " + loader;
    return target;
}

AuthUiState Screen() {
    AuthUiState state;
    state.showDeviceCode = false;
    state.title = L"Bandit Launcher";
    return state;
}

AuthUiState ModsPage(int tab) {
    AuthUiState state = Screen();
    state.showModsPage = true;
    state.selectedModsTab = tab;
    state.activeProfileName = L"Survival";
    state.modsTargets = {
        Target(L"1.21.11", L"fabric", L"0.20.1"),
        Target(L"1.21.11", L"neoforge", L"21.11.20"),
        Target(L"1.21.1", L"fabric", L"0.20.1"),
        Target(L"1.20.1", L"forge", L"47.4.0"),
        Target(L"26.2", L"fabric", L"0.20.1"),
    };
    state.modsBrowseTargetId = state.modsTargets.front().targetId;
    state.modsCards = CardsFor(tab);
    state.status = std::to_wstring(state.modsCards.size()) + L" of 1812";
    return state;
}

AuthUiState Detail(int tab) {
    AuthUiState state = ModsPage(tab);
    state.modsDetailOpen = true;
    state.modsDetailCard = state.modsCards.front();
    for (const ModCard& card : state.modsCards) {
        if (card.projectId == L"__bandit_pack__") continue;
        state.modsDetailCard = card;
        break;
    }
    state.modsDetailMeta = L"Decoration, Utility  -  " + state.modsDetailCard.status;
    state.modsDetailBody = L"About\nA sample description so the body text has something to wrap.";
    return state;
}

AuthUiState BanditPackDetail() {
    AuthUiState state = ModsPage(modstab::kModpacks);
    state.modsDetailOpen = true;
    state.modsDetailCard = state.modsCards.front();
    state.modsDetailMeta = L"Version 1.0.0  -  Minecraft 1.21.11 / Fabric  -  14 mods";
    std::wstring& body = state.modsDetailBody;
    auto heading = [&](const wchar_t* text) {
        body += L"\n";
        state.modsDetailHead.push_back({ static_cast<UINT32>(body.size()), static_cast<UINT32>(wcslen(text)) });
        body += text;
        body += L"\n";
    };
    auto bullet = [&](const wchar_t* name, const wchar_t* about) {
        body += L"\u2022 ";
        state.modsDetailBold.push_back({ static_cast<UINT32>(body.size()), static_cast<UINT32>(wcslen(name)) });
        body += name;
        body += L" - ";
        body += about;
        body += L"\n";
    };
    body = L"A ready to play Minecraft 1.21.11 profile made for Xbox. It adds mods that make the game run smoother and comes with settings picked for the console. The Bandit Launcher server is already in the Multiplayer list.\n";
    heading(L"Mods");
    bullet(L"Sodium", L"Draws the world much faster");
    bullet(L"Lithium", L"Speeds up mobs, blocks and other game logic");
    bullet(L"FerriteCore", L"Uses less memory");
    bullet(L"ImmediatelyFast", L"Draws text, the HUD and entities faster");
    bullet(L"Entity Culling", L"Skips drawing mobs and chests you can't see");
    bullet(L"More Culling", L"Skips drawing more hidden block faces");
    bullet(L"C2ME", L"Loads and generates chunks faster in single player");
    bullet(L"ScalableLux", L"Faster lighting");
    heading(L"Settings");
    body += L"Render distance 10, simulation distance 6, solid leaves, fast clouds, fewer particles and no entity shadows. You can change any of them in Options.\n";
    heading(L"Server");
    bullet(L"Bandit Launcher", L"play.banditvault.co.uk");
    return state;
}

struct SampleMod {
    const wchar_t* jar;
    const wchar_t* project;
    const wchar_t* name;
    const wchar_t* description;
    const wchar_t* version;
    bool update;
};

const SampleMod kSampleMods[] = {
    { L"sodium-fabric-0.8.13+mc1.21.11.jar", L"AANobbMI", L"Sodium", L"A high-performance rendering engine replacement for Minecraft, which greatly improves frame rates and reduces micro-stutter.", L"0.8.13+mc1.21.11", true },
    { L"ImmediatelyFast-Fabric-1.14.3+1.21.11.jar", L"5ZwdcRci", L"ImmediatelyFast", L"Speed up immediate mode rendering in Minecraft", L"1.14.3+1.21.11", false },
    { L"modmenu-17.0.1.jar", L"mOgUt4GM", L"Mod Menu", L"Adds a mod menu to view the list of mods you have installed.", L"17.0.1", false },
    { L"fabric-api-0.141.6+1.21.11.jar", L"P7dR8mSH", L"Fabric API", L"Lightweight and modular API providing common hooks and intercompatibility measures utilized by mods using the Fabric toolchain.", L"0.141.6+1.21.11", true },
    { L"lithium-fabric-0.21.4+mc1.21.11.jar", L"gvQqBUqZ", L"Lithium", L"No-compromises game logic optimization mod, useful for both single-player games and multi-player servers.", L"0.21.4+mc1.21.11", false },
    { L"entityculling-fabric-1.12.2-mc1.21.11.jar", L"NNAgCjsB", L"Entity Culling", L"Using async path-tracing to hide Block-/Entities that are not visible", L"1.12.2", false },
    { L"moreculling-fabric-1.21.11-1.6.2.jar", L"51shyZVL", L"More Culling", L"A mod that changes how multiple types of culling are handled in order to improve performance", L"1.6.2", false },
    { L"ferritecore-8.2.0-fabric.jar", L"uXXizFIs", L"FerriteCore", L"Memory usage optimizations", L"8.2.0", false },
    { L"c2me-fabric-mc1.21.11-0.3.6.0.0.jar", L"VSNURh3q", L"Concurrent Chunk Management Engine (Fabric)", L"A Fabric mod designed to improve the chunk performance of Minecraft.", L"0.3.6.0.0+1.21.11", false },
    { L"ScalableLux-0.1.6+fabric.c25518a-all.jar", L"Ps1zyz6x", L"ScalableLux", L"A Fabric mod based on Starlight that improves the performance of light updates in Minecraft.", L"0.1.6+fabric.c25518a", false },
    { L"cloth-config-21.11.153-fabric.jar", L"9s6osm5g", L"Cloth Config API", L"Configuration Library for Minecraft Mods", L"21.11.153", false },
    { L"BadOptimizations-3.0.1-1.21.10-11.jar", L"g96Z4WVZ", L"BadOptimizations", L"Optimization mod that focuses on things other than rendering", L"3.0.1", false },
    { L"fast-ip-ping-v1.0.12-mc1.21.11-fabric.jar", L"9mtu0sUO", L"Fast IP Ping", L"Yeet the laggy reversed DNS lookup for literal IP server addresses", L"1.0.12", false },
    { L"placeholder-api-2.8.2+1.21.10.jar", L"eXts2L7r", L"Text Placeholder API", L"Placeholder and Text manipulation library for your Minecraft mods.", L"2.8.2+1.21.10", false },
};

AuthUiState ProfilePage(const wchar_t* id, const wchar_t* name, size_t modCount) {
    AuthUiState state = ModsPage(modstab::kProfiles);
    state.status.clear();
    state.isError = false;
    state.modsProfileOpen = true;
    state.modsProfileId = id;
    state.modsProfileName = name;
    state.modsProfileTargetText = L"1.21.11 Fabric 0.20.1";
    for (size_t i = 0; i < modCount; ++i) {
        const SampleMod& sample = kSampleMods[i % (sizeof(kSampleMods) / sizeof(kSampleMods[0]))];
        std::wstring jar = sample.jar;
        if (i >= sizeof(kSampleMods) / sizeof(kSampleMods[0])) jar = std::to_wstring(i) + L"-" + jar;
        state.modsProfileMods.push_back(jar);
        state.modsProfileModOff.push_back(false);
        ProfileModInfo info;
        info.name = sample.name;
        info.description = sample.description;
        info.version = sample.version;
        info.projectId = sample.project;
        info.iconPath = GetExecutableDir() + L"\\mod-icons\\" + sample.project + L".img";
        if (sample.update) {
            info.updateVersionId = L"next";
            info.updateVersionName = L"next";
        }
        state.modsProfileInfo[jar] = info;
    }
    RebuildProfileShown(state);
    return state;
}

void TurnOff(AuthUiState& state, const wchar_t* jar) {
    for (size_t i = 0; i < state.modsProfileMods.size(); ++i) {
        if (state.modsProfileMods[i] == jar) state.modsProfileModOff[i] = true;
    }
}

int ShownIndexOf(const AuthUiState& state, const wchar_t* jar) {
    for (size_t i = 0; i < state.modsProfileShown.size(); ++i) {
        if (state.modsProfileMods[static_cast<size_t>(state.modsProfileShown[i])] == jar) return static_cast<int>(i);
    }
    return 0;
}

int RailIndexOf(const AuthUiState& state, ProfileAction action) {
    const std::vector<ProfileAction> actions = ProfileActions(state);
    for (size_t i = 0; i < actions.size(); ++i) {
        if (actions[i] == action) return static_cast<int>(i);
    }
    return 0;
}

AuthUiState Settings(bool reporting, ModSource source, const wchar_t* keyHint, const wchar_t* note, bool configured) {
    AuthUiState state = Screen();
    state.showSettings = true;
    state.settingsLanguageName = L"English";
    state.settingsThemeName = themes::CurrentName();
    state.settingsReportingOn = reporting;
    state.settingsConfigured = configured;
    state.settingsInstallId = L"Reporting id 7f3c9a12-4be0-4c51-9d2e-0a61b5e8c3f4";
    state.settingsModSource = source;
    if (source == ModSource::CurseForge) state.settingsSelected = 4;
    state.settingsCurseForgeKeyHint = keyHint;
    state.settingsNote = note;
    return state;
}

AuthUiState Crash(bool details, bool consent) {
    AuthUiState state = Screen();
    state.showCrashScreen = true;
    state.crashHeadline = L"Minecraft crashed while loading mods";
    state.crashSuspectLine = L"Likely cause: sodium-fabric-0.6.13+mc1.21.11.jar\nMixin apply failed for net.minecraft.client.render.WorldRenderer";
    state.crashTrace =
        L"java.lang.RuntimeException: Mixin transformation of net.minecraft.class_761 failed\n"
        L"\tat net.fabricmc.loader.impl.launch.knot.KnotClassDelegate.getPostMixinClassByteArray(KnotClassDelegate.java:427)\n"
        L"\tat net.fabricmc.loader.impl.launch.knot.KnotClassDelegate.tryLoadClass(KnotClassDelegate.java:323)\n"
        L"Caused by: org.spongepowered.asm.mixin.throwables.MixinApplyError\n";
    state.crashConsentPayload = L"fingerprint 3f9a1c22b8e04d71\nphase mod_load\nloader fabric 0.20.1\n" + state.crashTrace;
    state.crashDetailsOpen = details;
    state.crashAskConsent = consent;
    state.crashButtonCount = consent ? 3 : 2;
    state.crashFootnote = consent ? L"" : L"Reported automatically. Turn reporting off in Settings.";
    return state;
}

AuthUiState Changelog(bool offer, int scroll, bool withBody) {
    AuthUiState state = Screen();
    state.showChangelog = true;
    state.changelogOffer = offer;
    state.changelogScroll = scroll;
    state.changelogUrl = L"https://github.com/veroxsity/JavaUWP/releases";
    if (offer) {
        state.changelogHeadline = L"Version 1.0.0.510 is available";
        state.changelogSub = L"You are running 1.0.0.509. Updating is up to you.";
        state.qr = GenerateLoginQrMatrix("https://github.com/veroxsity/JavaUWP/releases");
    } else {
        state.changelogHeadline = L"What's new";
        state.changelogSub = L"The latest changes, fetched from GitHub.";
    }
    if (!withBody) return state;

    // shaped like what FormatChangelog returns
    std::wstring& text = state.changelogBody;
    auto mark = [&](std::vector<std::pair<UINT32, UINT32>>& ranges, UINT32 start) {
        ranges.emplace_back(start, static_cast<UINT32>(text.size()) - start);
    };
    auto heading = [&](const wchar_t* line, bool major) {
        if (!text.empty()) text += L"\n";
        const UINT32 start = static_cast<UINT32>(text.size());
        text += line;
        mark(major ? state.changelogHead : state.changelogBold, start);
        text += L"\n";
    };
    auto paragraph = [&](const wchar_t* lead, const wchar_t* rest) {
        text += L"\n";
        const UINT32 start = static_cast<UINT32>(text.size());
        text += lead;
        mark(state.changelogBold, start);
        text += rest;
        text += L"\n";
    };
    heading(L"2026-10-23", true);
    heading(L"Added", false);
    paragraph(L"The launcher tells you when a new version is out.",
        L" It checks GitHub once when it opens, shows what changed and links to the download page. Skip a version to hide the notice until the next one appears. The check can be turned off in Settings.");
    paragraph(L"A What's new page on the main menu.",
        L" It shows the changelog without leaving the launcher, and works offline with the copy that came with your version.");
    heading(L"Fixed", false);
    paragraph(L"The native keyboard no longer stops some controller mods compiling.",
        L" Forge, NeoForge and 1.20.1 Fabric were left without their controller mod in published builds.");
    paragraph(L"Remote Files no longer blocks other devices while one browser tab sits idle.", L"");
    heading(L"2026-09-04", true);
    heading(L"Security", false);
    paragraph(L"The remote file server printed its access PIN into the log.",
        L" The file browser generates a six digit PIN per session, and that PIN was being written to the launch log, which is collected into crash zips. The PIN is no longer logged, there is now a retry limit and a lockout.");
    paragraph(L"Downloaded files were not always verified.",
        L" When a hash lookup failed, the error was swallowed and a blank hash was written into the download manifest, and a blank hash matched anything. Hash failures now stop the build instead.");
    heading(L"Fixed", false);
    paragraph(L"1.21.4 could not launch at all.",
        L" It failed on startup with a duplicate ASM error, before a single mod loaded. It now starts.");
    paragraph(L"The mod browser's target list ran off the bottom of the screen", L" once the catalogue grew past a handful of versions.");
    return state;
}

std::vector<Scene> Scenes() {
    std::vector<Scene> scenes;

    scenes.push_back({ L"signin-device-code", [] {
        AuthUiState state;
        state.userCode = L"QXR7-2KWM";
        state.verificationUri = L"microsoft.com/link";
        state.status = L"Waiting for you to sign in";
        state.secondsRemaining = 842;
        state.qr = GenerateLoginQrMatrix("https://www.microsoft.com/link?otc=QXR7-2KWM");
        return state;
    } });
    scenes.push_back({ L"signin-loading", [] {
        AuthUiState state = Screen();
        state.status = L"Downloading Minecraft 1.21.11 libraries";
        state.detail = L"412 of 980 files, 188 MB";
        state.progress = 0.42f;
        return state;
    } });
    scenes.push_back({ L"signin-launch-log", [] {
        AuthUiState state = Screen();
        state.status = L"Starting Minecraft";
        state.detail = L"1.21.11 Fabric 0.20.1, profile Survival";
        state.showLaunchLog = true;
        state.animation = 0.3f;
        state.launchLogText =
            L"[19:47:13] JNI_CreateJavaVM ok\n[19:47:14] Loading Minecraft 1.21.11 with Fabric Loader 0.20.1\n"
            L"[19:47:16] Loading 14 mods\n[19:47:21] Mixins applied\n[19:47:24] Backend library: LWJGL version 3.3.3";
        return state;
    } });

    for (auto page : {bandit::Home, bandit::Activity, bandit::Style, bandit::Storage, bandit::Downloads, bandit::Transfer, bandit::Welcome, bandit::Switcher}) {
        const wchar_t* names[] = {L"home", L"activity", L"appearance", L"storage", L"downloads", L"transfer", L"welcome", L"profiles"};
        scenes.push_back({names[page], [page] {
            AuthUiState s = Screen();
            s.showMainMenu = page == bandit::Home;
            s.storageUsedBytes = 41ull << 30;
            s.storageTotalBytes = 100ull << 30;
            auto& h = s.hub;
            h.page = page;
            h.user = L"Steve";
            h.profile = L"Survival";
            h.version = L"Minecraft 1.21.11   /   Fabric";
            h.theme = themes::CurrentName();
            h.recent = {{L"a", L"Survival", L"Fabric 1.21.11", 28, 94042}, {L"b", L"Sky Islands", L"Vanilla 1.21.8", 9, 21800}, {L"c", L"Creative", L"NeoForge 1.21.1", 5, 8420}};
            h.profiles = h.recent;
            h.recent[0].target = L"20 Dec   /   Fabric 1.21.11";
            h.recent[1].target = L"18 Dec   /   Vanilla 1.21.8";
            h.recent[2].target = L"15 Dec   /   NeoForge 1.21.1";
            h.nextFile = L"Next   /   lwjgl-3.3.3.jar";
            h.launches = 42;
            h.seconds = 124262;
            h.week = {2700, 5400, 0, 8200, 3500, 12100, 6300};
            h.weekday = 0;
            h.sizes = {9ull << 30, 5ull << 30, 680ull << 20, 92ull << 20, 802ull << 20};
            h.code = L"BL1-bandit-00100";
            h.history = {L"20 Dec   /   1.21.11   /   284 MB", L"18 Dec   /   1.21.8   /   96 MB", L"15 Dec   /   1.21.1   /   412 MB"};
            h.speed = 18ull << 20;
            h.remaining = 390ull << 20;
            h.pending = 142;
            s.progress = .68f;
            s.detail = L"304/446 files   828/1218 MB";
            for (unsigned i = 0; i < 48; ++i) h.samples.push_back((8ull + i % 6 + i / 5 + (i * 17) % 7) << 20);
            return s;
        }});
    }
    const auto home = std::find_if(scenes.begin(), scenes.end(), [](const Scene& scene) {
        return scene.name == L"home";
    })->build;
    scenes.push_back({L"transfer-long", [] {
        AuthUiState state = Screen();
        state.hub.page = bandit::Transfer;
        state.hub.speed = 1ull << 20;
        state.hub.remaining = 1800ull << 20;
        state.hub.pending = 446;
        state.detail = L"0/446 files   0/1800 MB";
        return state;
    }});
    for (auto page : {bandit::Activity, bandit::Downloads}) {
        scenes.push_back({page == bandit::Activity ? L"activity-empty" : L"downloads-empty", [page] {
            AuthUiState state = Screen();
            state.hub.page = page;
            return state;
        }});
    }
    scenes.push_back({L"manage", [home] {
        auto s = home();
        s.selectedMenuIndex = bandit::Space;
        return s;
    }});
    scenes.push_back({L"home-frost", [home] {
        auto s = home();
        themes::SetTheme(L"frost");
        s.hub.page = bandit::Home;
        s.hub.theme = themes::CurrentName();
        s.hub.blur = 2;
        s.hub.compact = 1;
        s.selectedMenuIndex = bandit::Looks;
        s.showMainMenu = true;
        return s;
    }});
    const auto appearance = std::find_if(scenes.begin(), scenes.end(), [](const Scene& scene) {
        return scene.name == L"appearance";
    })->build;
    scenes.push_back({L"appearance-frost", [appearance] {
        auto s = appearance();
        themes::SetTheme(L"frost");
        s.hub.theme = themes::CurrentName();
        s.hub.accent = 6;
        return s;
    }});
    scenes.push_back({L"home-midnight", [home] {
        auto s = home();
        themes::SetTheme(L"midnight");
        s.hub.page = bandit::Home;
        s.hub.theme = themes::CurrentName();
        s.hub.accent = 2;
        s.selectedMenuIndex = bandit::Mods;
        s.showMainMenu = true;
        return s;
    }});
    scenes.push_back({ L"main-menu", [] {
        AuthUiState state = Screen();
        state.showMainMenu = true;
        state.title = L"Steve";
        state.status = L"Ready to play 1.21.11 Fabric";
        state.detail = L"Profile Survival, 12 mods";
        state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
        state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
        return state;
    } });
    scenes.push_back({ L"main-menu-storage-full", [] {
        AuthUiState state = Screen();
        state.selectedMenuIndex = bandit::Space;
        state.showMainMenu = true;
        state.title = L"Steve";
        state.status = L"Ready to play 1.21.11 Fabric";
        state.detail = L"Profile Survival, 12 mods";
        state.storageUsedBytes = 94ull * 1024 * 1024 * 1024;
        state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
        return state;
    } });
    scenes.push_back({ L"main-menu-raccoon", [] {
        AuthUiState state = Screen();
        state.showMainMenu = true;
        state.title = L"Steve";
        state.status = L"Ready to play 1.21.11 Fabric";
        state.detail = L"Profile Survival, 12 mods";
        state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
        state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
        state.raccoonStartedAt = GetTickCount64() - 5215;
        return state;
    } });
    scenes.push_back({ L"main-menu-update", [] {
        AuthUiState state = Screen();
        state.showMainMenu = true;
        state.updateAvailable = true;
        state.title = L"Steve";
        state.status = L"Ready to play 1.21.11 Fabric";
        state.detail = L"Profile Survival, 12 mods";
        state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
        state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
        return state;
    } });
    scenes.push_back({ L"changelog-page", [] { return Changelog(false, 0, true); } });
    scenes.push_back({ L"changelog-scrolled", [] { return Changelog(false, 7, true); } });
    scenes.push_back({ L"changelog-empty", [] { return Changelog(false, 0, false); } });
    scenes.push_back({ L"update-offer", [] { return Changelog(true, 0, true); } });
    scenes.push_back({ L"update-offer-skip-selected", [] {
        AuthUiState state = Changelog(true, 0, true);
        state.changelogSelected = 1;
        return state;
    } });
    scenes.push_back({ L"remote-files", [] {
        AuthUiState state = Screen();
        state.showRemoteFiles = true;
        // shaped like what the remote files loop in launcher_ui.cpp sets
        state.status = L"Remote file manager is running";
        state.detail = L"Open http://192.168.1.50:27632\nPIN: 705143";
        return state;
    } });
    scenes.push_back({ L"remote-files-error", [] {
        AuthUiState state = Screen();
        state.showRemoteFiles = true;
        state.isError = true;
        state.status = L"Remote Files has no LAN address";
        state.detail = L"Could not find a connected IPv4 LAN address. Connect to the local network and try again.";
        return state;
    } });

    scenes.push_back({ L"settings-modrinth", [] { return Settings(true, ModSource::Modrinth, L"", L"", true); } });
    scenes.push_back({ L"settings-curseforge-no-key", [] { return Settings(false, ModSource::CurseForge, L"", L"", true); } });
    scenes.push_back({ L"settings-curseforge-key", [] {
        return Settings(true, ModSource::CurseForge, L"ends 9f2a", L"Mod source set to CurseForge", true);
    } });
    scenes.push_back({ L"settings-unconfigured", [] { return Settings(false, ModSource::Modrinth, L"", L"", false); } });

    scenes.push_back({ L"crash-summary", [] { return Crash(false, false); } });
    scenes.push_back({ L"crash-details", [] { return Crash(true, false); } });
    scenes.push_back({ L"crash-consent", [] { return Crash(false, true); } });

    for (int tab = 0; tab < modstab::kCount; ++tab) {
        std::wstring label = ModsTabAt(tab).label;
        for (wchar_t& c : label) c = c == L' ' ? L'-' : static_cast<wchar_t>(towlower(c));
        scenes.push_back({ L"mods-" + std::to_wstring(tab) + L"-" + label, [tab] { return ModsPage(tab); } });
    }
    scenes.push_back({ L"mods-detail-modpack", [] { return Detail(modstab::kModpacks); } });
    scenes.push_back({ L"mods-detail-bandit-pack", [] { return BanditPackDetail(); } });
    scenes.push_back({ L"mods-detail-resource-pack", [] { return Detail(modstab::kResourcePacks); } });
    scenes.push_back({ L"mods-detail-shader", [] { return Detail(modstab::kShaders); } });
    scenes.push_back({ L"mods-profile-open", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.activeProfileId = L"survival";
        return state;
    } });
    scenes.push_back({ L"mods-profile-play", [] {
        return ProfilePage(L"survival", L"Survival", 8);
    } });
    scenes.push_back({ L"mods-profile-checking", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.modsProfileChecking = true;
        for (auto& entry : state.modsProfileInfo) entry.second.updateVersionId.clear();
        state.modsProfileInfo.erase(L"lithium-fabric-0.21.4+mc1.21.11.jar");
        state.modsProfileInfo.erase(L"ferritecore-8.2.0-fabric.jar");
        RebuildProfileShown(state);
        state.modsProfileRailSel = 1;
        return state;
    } });
    scenes.push_back({ L"mods-profile-mods-off", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        TurnOff(state, L"ImmediatelyFast-Fabric-1.14.3+1.21.11.jar");
        TurnOff(state, L"modmenu-17.0.1.jar");
        state.status = L"Turned off ImmediatelyFast";
        state.modsProfileFocus = profilefocus::kGrid;
        state.modsProfileSel = ShownIndexOf(state, L"ImmediatelyFast-Fabric-1.14.3+1.21.11.jar");
        return state;
    } });
    scenes.push_back({ L"mods-profile-search", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.modsProfileQuery = L"cull";
        state.modsProfileSearchEditing = true;
        state.modsProfileFocus = profilefocus::kSearch;
        RebuildProfileShown(state);
        return state;
    } });
    scenes.push_back({ L"mods-profile-search-none", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.modsProfileQuery = L"create";
        state.modsProfileFocus = profilefocus::kSearch;
        RebuildProfileShown(state);
        return state;
    } });
    scenes.push_back({ L"mods-profile-many", [] {
        AuthUiState state = ProfilePage(L"big-pack", L"All The Mods Lite", 40);
        state.modsProfileFocus = profilefocus::kGrid;
        state.modsProfileSel = 9;
        state.modsProfileScroll = 2;
        return state;
    } });
    scenes.push_back({ L"mods-profile-updating", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.status = L"Updating Fabric API";
        state.modsProfileRailSel = 1;
        return state;
    } });
    scenes.push_back({ L"mods-profile-duplicate", [] {
        AuthUiState state = ProfilePage(L"survival-copy", L"Survival copy", 2);
        state.status = L"Made Survival copy. Pick Rename to change its name.";
        state.modsProfileRailSel = RailIndexOf(state, ProfileAction::Duplicate);
        return state;
    } });
    scenes.push_back({ L"mods-profile-empty", [] {
        AuthUiState state = ProfilePage(L"fresh", L"New profile", 0);
        return state;
    } });
    scenes.push_back({ L"mods-target-open", [] {
        AuthUiState state = ModsPage(modstab::kPopular);
        state.modsFocus = 3;
        state.modsTargetOpen = true;
        state.modsTargetSel = 1;
        return state;
    } });
    scenes.push_back({ L"mods-empty", [] {
        AuthUiState state = ModsPage(modstab::kShaders);
        state.modsCards.clear();
        state.modsSearchQuery = L"nothing matches this";
        state.status = L"No shaders found";
        return state;
    } });
    scenes.push_back({ L"mods-error", [] {
        AuthUiState state = ModsPage(modstab::kPopular);
        state.modsSource = ModSource::CurseForge;
        state.modsCards.clear();
        state.status = L"No CurseForge API key is set. Add one in Remote Files.";
        state.isError = true;
        return state;
    } });
    scenes.push_back({ L"mods-search-typing", [] {
        AuthUiState state = ModsPage(modstab::kResourcePacks);
        state.modsFocus = 1;
        state.modsSearchEditing = true;
        state.modsSearchQuery = L"fresh anim";
        return state;
    } });
    scenes.push_back({ L"mods-search-raccoon", [] {
        AuthUiState state = ModsPage(modstab::kPopular);
        state.modsSearchQuery = L"raccoon";
        state.raccoonStartedAt = GetTickCount64() - 9015;
        return state;
    } });

    // focus somewhere other than the first control, where a weak focus style would hide
    scenes.push_back({ L"focus-main-menu-settings", [] {
        AuthUiState state = Screen();
        state.showMainMenu = true;
        state.updateAvailable = true;
        state.selectedMenuIndex = bandit::Settings;
        state.title = L"Steve";
        state.status = L"Ready to play 1.21.11 Fabric";
        state.detail = L"Profile Survival, 12 mods";
        state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
        state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
        return state;
    } });
    scenes.push_back({ L"focus-mods-grid", [] {
        AuthUiState state = ModsPage(modstab::kPopular);
        state.modsFocus = 2;
        state.selectedModIndex = 1;
        state.modsCards[0].installed = true;
        state.modsCards[0].status = L"Installed";
        return state;
    } });
    scenes.push_back({ L"focus-mods-source", [] {
        AuthUiState state = ModsPage(modstab::kLatest);
        state.modsFocus = 4;
        return state;
    } });
    scenes.push_back({ L"focus-settings-mouse", [] {
        AuthUiState state = Settings(true, ModSource::Modrinth, L"", L"", true);
        state.settingsMenuMouseSpeed = 125;
        return state;
    } });
    scenes.push_back({ L"focus-settings-source", [] {
        AuthUiState state = Settings(true, ModSource::Modrinth, L"", L"", true);
        state.settingsSelected = 4;
        return state;
    } });
    scenes.push_back({L"focus-settings-delete", [] {
        AuthUiState state = Settings(true, ModSource::Modrinth, L"", L"", true);
        state.settingsSelected = 8;
        return state;
    }});
    scenes.push_back({L"wipe-confirm-first", [] {
        AuthUiState state;
        state.showWipeConfirm = true;
        state.wipeStage = 0;
        state.wipeBytes = (14ull << 30) + (1574ull << 20);
        return state;
    }});
    scenes.push_back({L"wipe-confirm-final", [] {
        AuthUiState state;
        state.showWipeConfirm = true;
        state.wipeStage = 1;
        state.wipeSelected = 0;
        state.wipeBytes = (14ull << 30) + (1574ull << 20);
        return state;
    }});
    scenes.push_back({L"wipe-confirm-armed", [] {
        AuthUiState state;
        state.showWipeConfirm = true;
        state.wipeStage = 1;
        state.wipeSelected = 1;
        state.wipeBytes = (14ull << 30) + (1574ull << 20);
        return state;
    }});
    scenes.push_back({ L"focus-profile-grid", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.activeProfileId = L"survival";
        state.modsProfileFocus = profilefocus::kGrid;
        state.modsProfileSel = ShownIndexOf(state, L"sodium-fabric-0.8.13+mc1.21.11.jar");
        return state;
    } });
    scenes.push_back({ L"focus-profile-delete", [] {
        AuthUiState state = ProfilePage(L"survival", L"Survival", 8);
        state.modsProfileControllerModEnabled = false;
        state.modsProfileRailSel = RailIndexOf(state, ProfileAction::Delete);
        state.status = L"Backed up Survival";
        return state;
    } });
    scenes.push_back({ L"mods-profile-vanilla", [] {
        AuthUiState state = ProfilePage(L"vanilla", L"Vanilla", 0);
        state.modsProfileBuiltin = true;
        state.modsProfileTargetText = TargetProfileText(Target(L"1.21.11", L"vanilla", L"none"));
        return state;
    } });
    scenes.push_back({ L"mods-detail-warning", [] {
        AuthUiState state = Detail(modstab::kPopular);
        state.modsCompatWarn = true;
        state.modsCompatNote = L"Crashes on start because it needs a graphics feature the console does not have.";
        return state;
    } });
    scenes.push_back({ L"unsupported-console", [] {
        AuthUiState state = Screen();
        state.status = L"Xbox One is not supported";
        state.detail = L"Bandit Launcher needs an Xbox Series X or Xbox Series S.";
        state.progress = 1.0f;
        state.isError = true;
        return state;
    } });
    scenes.push_back({ L"signin-error", [] {
        AuthUiState state = Screen();
        state.isError = true;
        state.status = L"This Microsoft account does not own Minecraft Java Edition";
        state.detail = L"Sign in with the account that bought the game, then try again.";
        state.progress = 1.0f;
        return state;
    } });

    for (const themes::Theme& theme : themes::Themes()) {
        std::wstring slug = theme.id;
        for (wchar_t& c : slug) c = c == L':' ? L'-' : static_cast<wchar_t>(towlower(c));
        const std::wstring id = theme.id;
        scenes.push_back({ L"theme-" + slug + L"-main-menu", [id] {
            themes::SetTheme(id);
            AuthUiState state = Screen();
            state.showMainMenu = true;
            state.updateAvailable = true;
            state.selectedMenuIndex = 1;
            state.title = L"Steve";
            state.status = L"Ready to play 1.21.11 Fabric";
            state.detail = L"Profile Survival, 12 mods";
            state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
            state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
            return state;
        } });
        scenes.push_back({ L"theme-" + slug + L"-settings", [id] {
            themes::SetTheme(id);
            AuthUiState state = Settings(true, ModSource::Modrinth, L"", L"Theme set to this one.", true);
            state.settingsSelected = 7;
            return state;
        } });
        scenes.push_back({ L"theme-" + slug + L"-mods", [id] {
            themes::SetTheme(id);
            AuthUiState state = ModsPage(modstab::kPopular);
            state.modsFocus = 2;
            state.selectedModIndex = 1;
            state.modsCards[0].installed = true;
            state.modsCards[0].status = L"Installed";
            return state;
        } });
        scenes.push_back({ L"theme-" + slug + L"-launch-log", [id] {
            themes::SetTheme(id);
            AuthUiState state = Screen();
            state.status = L"Starting Minecraft";
            state.detail = L"1.21.11 Fabric 0.20.1, profile Survival";
            state.showLaunchLog = true;
            state.animation = 0.3f;
            state.launchLogText = L"[19:47:13] JNI_CreateJavaVM ok\n[19:47:16] Loading 14 mods\n[19:47:21] Mixins applied";
            return state;
        } });
        scenes.push_back({ L"theme-" + slug + L"-crash", [id] {
            themes::SetTheme(id);
            return Crash(false, true);
        } });
    }

    return scenes;
}

// every com object the renderer holds has to be released before CoUninitialize, so it lives in here
double Luminance(unsigned color) {
    auto channel = [&](int shift) {
        const double value = (color >> shift & 255) / 255.0;
        return value <= 0.04045 ? value / 12.92 : pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(16) + 0.7152 * channel(8) + 0.0722 * channel(0);
}

bool AccentsReadable() {
    for (const auto& theme : themes::Themes()) {
        themes::SetTheme(theme.id);
        const auto palette = themes::Current();
        for (int i = 1; i < 7; ++i) {
            const double a = Luminance(bandit::Accent(i, 0, palette.bg));
            const double b = Luminance(palette.bg);
            if (((std::max)(a, b) + 0.05) / ((std::min)(a, b) + 0.05) < 4.5) {
                fwprintf(stderr, L"Accent %d is hard to read on %s\n", i, theme.id.c_str());
                return false;
            }
        }
    }
    return true;
}

bool DashboardChecks(const std::wstring& outDir) {
    using namespace bandit;
    if (!AccentsReadable()) return false;
    bool seen[kMainMenuItems] = {true};
    for (int pass = 0; pass < kMainMenuItems; ++pass)
        for (int i = 0; i < kMainMenuItems; ++i)
            if (seen[i]) {
                for (int step : {-1, 1})
                    for (int next : {MoveHome(i, step, 0), MoveHome(i, 0, step)}) {
                        if (next < 0 || next >= kMainMenuItems) return false;
                        seen[next] = true;
                    }
            }
    for (bool reachable : seen)
        if (!reachable) return false;
    if (MoveHome(Play, 0, -1) != Play || MoveHome(News, 0, 1) != News || MoveHome(Logout, -1, 0) != Play ||
        MoveHome(Play, 1, 0) != Looks || MoveHome(Looks, 0, -1) != Looks || MoveHome(Play, 0, 1) != Mods) return false;
    PadRepeat held;
    if (held.Step(1, 0) != 1 || held.Step(1, 390) != 0 || held.Step(1, 404) != 1 ||
        held.Step(1, 405) != 0 || held.Step(-1, 406) != -1) return false;
    Dashboard sample;
    sample.accent = 4;
    sample.wallpaper = 2;
    sample.dim = 5;
    sample.blur = 3;
    sample.compact = 1;
    sample.limit = 5;
    sample.workers = 2;
    auto code = Code(sample);
    Dashboard check;
    if (!Apply(check, code, false) || Code(check) != code || Apply(check, L"BL1-bandit-99999", false)) return false;

    std::wstring temp = outDir + L"\\dashboard-test-" + std::to_wstring(GetCurrentProcessId());
    if (!CreateDirectoryW(temp.c_str(), nullptr)) return false;
    EnsureProfilesInitialized(temp);
    const auto profile = CreateProfile(temp, L"Upgrade fixture");
    const auto dir = ProfileGameDir(temp, profile);
    const auto world = dir + L"\\saves\\Existing\\level.dat";
    const auto options = dir + L"\\options.txt";
    const auto mod = ProfileModsDir(temp, profile) + L"\\existing.jar";
    bool ok = !profile.empty() && SetActiveProfileId(temp, profile) &&
        WriteTextFile(world, L"world fixture") && WriteTextFile(options, L"music:0.4") && WriteTextFile(mod, L"existing mod");
    EnsureProfilesInitialized(temp);
    LoadActivity(check, temp);
    LoadOptions(check, temp);
    ok = ok && check.launches == 0 && check.profile == L"Upgrade fixture" && SaveOptions(sample, temp);
    LoadOptions(check, temp);
    ok = ok && Code(check) == code && check.limit == 5 && check.workers == 2;
    RecordTransfer(check, temp, L"1.21.11", 1048576);
    LoadOptions(check, temp);
    ok = ok && check.history.size() == 1;
    { Session session(temp, L"test"); }
    { Session session(temp, L"test"); }
    Ledger log(temp);
    ok = ok && log.sessions[L"test"].launches == 2;
    auto cache = temp + L"\\mesa_cache";
    ok = ok && EnsureDirectoryTree(cache) && WriteTextFile(cache + L"\\sample.txt", L"cache") &&
        DirectoryTreeBytes(cache) == 5 && DeleteDirectoryContents(cache) == 0 &&
        DirectoryTreeBytes(cache) == 0 && DirectoryTreeBytes(temp) > 0;
    ok = ok && GetActiveProfileId(temp) == profile && Read(world) == L"world fixture" &&
        Read(options) == L"music:0.4" && Read(mod) == L"existing mod";
    ok = ok && DeleteDirectoryContents(temp) == 0 && DirectoryTreeBytes(temp) == 0;
    return DeleteDirectoryTree(temp) && ok;
}

int CountInLog(const std::wstring& text) {
    std::vector<unsigned char> bytes;
    if (!ReadBinaryFileLimited(GetExecutableDir() + L"\\mc_launch.log", bytes, 64 * 1024 * 1024)) return 0;
    bytes.push_back(0);
    const std::wstring log = a2w(reinterpret_cast<const char*>(bytes.data()));
    int count = 0;
    for (size_t at = log.find(text); at != std::wstring::npos; at = log.find(text, at + text.size())) ++count;
    return count;
}

bool DamagedPictureCheck(AuthScreenRenderer& renderer, const std::wstring& outDir) {
    const std::wstring picture = outDir + L"\\damaged-picture.tmp";
    const std::wstring message = L"Bitmap decoder failed " + picture;
    AuthUiState state = Screen();
    state.showMainMenu = true;
    state.hub.wallpaper = 3;
    state.hub.background = picture;
    const int before = CountInLog(message);
    bool ok = WriteTextFile(picture, L"not a picture");
    for (int i = 0; i < 5; ++i) renderer.Render(state);
    ok = ok && CountInLog(message) == before + 1;
    ok = ok && WriteTextFile(picture, L"still not a picture");
    for (int i = 0; i < 5; ++i) renderer.Render(state);
    ok = ok && CountInLog(message) == before + 2;
    return DeleteFileW(picture.c_str()) && ok;
}

int RenderAll(const std::wstring& outDir) {
    if (!DashboardChecks(outDir)) {
        fwprintf(stderr, L"Dashboard checks failed\n");
        return 1;
    }
    wprintf(L"DASHBOARD_CHECKS_OK\n");
    // the console reports a 1920x1080 view at scale 1, and the layout and font sizes are fixed to it
    AuthScreenRenderer renderer;
    if (!renderer.InitializeOffscreen(1920.0f, 1080.0f, 1.0f)) {
        fwprintf(stderr, L"could not create the offscreen renderer\n");
        return 1;
    }

    int failures = 0;
    if (!DamagedPictureCheck(renderer, outDir)) {
        fwprintf(stderr, L"Damaged picture is loaded more than once\n");
        ++failures;
    }
    for (const Scene& scene : Scenes()) {
        themes::SetTheme(L"bandit");
        auto state = scene.build();
        renderer.FreezeClock(state.raccoonStartedAt ? 0 :
            scene.name == L"manage" ? 48800 :
            scene.name == L"home-midnight" ? 83400 :
            scene.name == L"home-frost" ? 26500 :
            scene.name == L"home" ? 87500 : 71000);
        renderer.Render(state);
        auto checkRows = [&](float x, std::initializer_list<float> centers) {
            int id = 0;
            for (float y : centers) {
                if (renderer.HitTest(x, y) != 9000 + id) {
                    fwprintf(stderr, L"%s row %d is unreachable\n", scene.name.c_str(), id);
                    ++failures;
                }
                ++id;
            }
        };
        if (scene.name == L"appearance") checkRows(300, {221, 313, 405, 497, 589, 681, 773, 865});
        if (scene.name == L"storage") checkRows(1450, {342, 456, 570, 808});
        if (scene.name == L"downloads") checkRows(300, {251, 365, 510});
        if (scene.name == L"profiles") checkRows(300, {260, 404, 548});
        if (scene.name == L"welcome" || scene.name == L"transfer") checkRows(220, {965});
        if (state.showWipeConfirm && (renderer.HitTest(300, 810) != launchhit::kWipeButtonBase || renderer.HitTest(1300, 810) != launchhit::kWipeButtonBase + 1)) ++failures;
        if (state.showSettings && !state.showWipeConfirm) {
            for (int i = 0; i < 9; ++i)
                if (renderer.HitTest(300, 222.f + 80.f * i) != launchhit::kSettingsRowBase + i) ++failures;
        }
        if (scene.name == L"home" || scene.name == L"manage") {
            int start = scene.name == L"home" ? 0 : bandit::RowLength;
            for (int i = 0; i < kMainMenuItems; ++i) {
                D2D1_RECT_F r{};
                bool visible = renderer.MainMenuItemRect(i, r);
                if (visible != (i >= start && i < start + bandit::RowLength)) ++failures;
                if (visible && (r.left < 96 || r.right > 1824 || r.top < 54 || r.bottom > 1026 || r.right <= r.left || r.bottom <= r.top)) ++failures;
            }
        }
        const std::wstring path = outDir + L"\\" + scene.name + L".png";
        if (renderer.SaveFramePng(path)) {
            wprintf(L"%s\n", path.c_str());
        } else {
            fwprintf(stderr, L"could not write %s\n", path.c_str());
            ++failures;
        }
    }
    return failures;
}

int RenderRaccoonWalk(const std::wstring& outDir) {
    AuthScreenRenderer renderer;
    if (!renderer.InitializeOffscreen(1920.0f, 1080.0f, 1.0f)) {
        fwprintf(stderr, L"could not create the offscreen renderer\n");
        return 1;
    }
    themes::SetTheme(L"bandit");
    const std::wstring dir = outDir + L"\\raccoon-walk";
    CreateDirectoryW(dir.c_str(), nullptr);

    AuthUiState state = Screen();
    state.showMainMenu = true;
    state.title = L"Steve";
    state.status = L"Ready to play 1.21.11 Fabric";
    state.detail = L"Profile Survival, 12 mods";
    state.storageUsedBytes = 41ull * 1024 * 1024 * 1024 + 300ull * 1024 * 1024;
    state.storageTotalBytes = 100ull * 1024 * 1024 * 1024;
    const ULONGLONG start = 600000;
    state.raccoonStartedAt = start;

    const int frames = (1920 + raccoon_walk::kFrameW) / raccoon_walk::kStepPx + 10;
    for (int i = 0; i < frames; ++i) {
        renderer.FreezeClock(start + static_cast<ULONGLONG>(i) * 1000 / raccoon_walk::kFramesPerSecond + 10);
        renderer.Render(state);
        wchar_t name[32] = {};
        swprintf_s(name, L"\\frame-%04d.png", i);
        if (!renderer.SaveFramePng(dir + name)) {
            fwprintf(stderr, L"could not write %s%s\n", dir.c_str(), name);
            return 1;
        }
    }
    wprintf(L"%s\n", dir.c_str());
    return 0;
}

}

int wmain(int argc, wchar_t** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const std::wstring outDir = argc > 1 ? argv[1] : L"ui-preview-out";
    i18n::Init();
    bool raccoonWalk = false;
    for (int i = 2; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--raccoon-walk") raccoonWalk = true;
        else if (!arg.empty()) i18n::SetLanguage(arg.c_str());
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exeDir = exe;
    exeDir.resize(exeDir.find_last_of(L'\\'));
    themes::Reload(exeDir + L"\\themes");
    CreateDirectoryW(outDir.c_str(), nullptr);
    const int failures = raccoonWalk ? RenderRaccoonWalk(outDir) : RenderAll(outDir);
    CoUninitialize();
    return failures == 0 ? 0 : 1;
}
