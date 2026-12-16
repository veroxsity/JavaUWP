static void MeasureBandit(const std::wstring& root, AuthScreenRenderer* renderer, AuthUiState& state, int clear = -1) {
    auto& h = state.hub;
    h.scanning = true;
    h.note = Tr(L"Measuring files...");
    std::atomic<bool> done{false};
    std::array<unsigned long long, 5> sizes{};
    bool ok = true;
    std::thread worker([&] {
        auto cache = root + L"\\mesa_cache";
        auto logs = LogsPreviousDir(root);
        if (clear == 0 || clear == 1) {
            auto path = clear == 0 ? cache : logs;
            DWORD attr = GetFileAttributesW(path.c_str());
            ok = !root.empty() && root == GetLocalStateDir() && attr != INVALID_FILE_ATTRIBUTES &&
                 (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
                 DeleteDirectoryContents(path) == 0;
        }
        sizes[0] = DirectoryTreeBytes(ProfilesRoot(root));
        for (auto dir : {L"\\runtime", L"\\game", L"\\jre", L"\\jre21", L"\\jre25"})
            sizes[1] += DirectoryTreeBytes(root + dir);
        sizes[2] = DirectoryTreeBytes(cache);
        sizes[3] = DirectoryTreeBytes(logs);
        auto total = DirectoryTreeBytes(root);
        auto known = sizes[0] + sizes[1] + sizes[2] + sizes[3];
        sizes[4] = total > known ? total - known : 0;
        done = true;
    });
    while (!done.load()) {
        RenderAuth(renderer, state);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    worker.join();
    h.sizes = sizes;
    h.scanning = false;
    h.note = clear < 0 ? L"" : ok ? Tr(L"Cleanup complete.") : Tr(L"Some files could not be deleted");
}

enum class DashboardExit { Back, Repair, Wiped };
static DashboardExit OpenDashboard(ICoreWindow* window, AuthScreenRenderer* renderer, AuthUiState& state,
                                   const std::wstring& root, bandit::Page page) {
    using namespace ABI::Windows::System;
    auto& h = state.hub;
    h.page = page;
    h.openedAt = GetTickCount64();
    h.focus = 0;
    h.confirm = -1;
    h.note.clear();
    state.showMainMenu = false;
    int count = page == bandit::Storage ? 4 : page == bandit::Style ? 8 : page == bandit::Downloads ? 3 : 1;
    if (page == bandit::Switcher) {
        auto rank = [&](const bandit::Entry& profile) {
            return std::find_if(h.recent.begin(), h.recent.end(), [&](const auto& r) { return r.id == profile.id; }) -
                   h.recent.begin();
        };
        std::stable_sort(h.profiles.begin(), h.profiles.end(),
                         [&](const auto& x, const auto& y) { return rank(x) < rank(y); });
        count = int(h.profiles.size());
        auto id = GetActiveProfileId(root);
        for (int i = 0; i < count; ++i)
            if (h.profiles[i].id == id)
                h.focus = i;
    }
    if (page == bandit::Storage)
        MeasureBandit(root, renderer, state);
    WaitForMenuKeysReleased(window, renderer, state);
    DashboardExit result = DashboardExit::Back;
    unsigned prev = 0;
    bandit::PadRepeat repeat;
    for (;;) {
        RenderAuth(renderer, state);
        auto& mouse = LauncherMouseInstance();
        int hit = mouse.Visible() && mouse.TakeClick() ? renderer->HitTest(mouse.X(), mouse.Y()) : launchhit::kNone;
        unsigned keys = 0;
        if (AnyVirtualKeyDown(window, {VirtualKey_Up, VirtualKey_GamepadDPadUp, VirtualKey_GamepadLeftThumbstickUp}))
            keys |= 1;
        if (AnyVirtualKeyDown(window,
                              {VirtualKey_Down, VirtualKey_GamepadDPadDown, VirtualKey_GamepadLeftThumbstickDown}))
            keys |= 2;
        if (AnyVirtualKeyDown(window,
                              {VirtualKey_Left, VirtualKey_GamepadDPadLeft, VirtualKey_GamepadLeftThumbstickLeft}))
            keys |= 4;
        if (AnyVirtualKeyDown(window,
                              {VirtualKey_Right, VirtualKey_GamepadDPadRight, VirtualKey_GamepadLeftThumbstickRight}))
            keys |= 8;
        if (AnyVirtualKeyDown(window, {VirtualKey_GamepadA, VirtualKey_Enter, VirtualKey_Space}))
            keys |= 16;
        if (AnyVirtualKeyDown(window, {VirtualKey_GamepadB, VirtualKey_Escape}))
            keys |= 32;
        unsigned edge = keys & ~prev;
        prev = keys;
        if ((edge & 32) || hit == launchhit::kBack) {
            if (h.confirm < 0)
                break;
            h.confirm = -1;
            h.note.clear();
            continue;
        }
        int old = h.focus;
        int step = repeat.Step(int((keys & 2) != 0) - int((keys & 1) != 0), GetTickCount64());
        h.focus = std::clamp(h.focus + step, 0, count - 1);
        bool click = hit >= 9000 && hit < 9000 + count;
        if (click)
            h.focus = hit - 9000;
        if (old != h.focus) {
            h.note.clear();
            h.confirm = -1;
        }
        bool select = click || (!step && (edge & 16));
        bool cycle = (page == bandit::Style && h.focus < 6) || (page == bandit::Downloads && h.focus < 2);
        if (!select && !(cycle && (edge & 12))) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (page == bandit::Welcome || page == bandit::Activity)
            break;
        if (page == bandit::Switcher) {
            if (RemoteFileImportRunning() || !SetActiveProfileId(root, h.profiles[h.focus].id)) {
                h.note = Tr(L"Could not change profile.");
                continue;
            }
            bandit::LoadActivity(h, root);
            break;
        }
        int delta = (edge & 4) ? -1 : 1;
        auto shift = [&](int n, int size) { return (n + size + delta) % size; };
        h.note.clear();
        if (page == bandit::Storage) {
            if (RemoteFileImportRunning()) {
                h.note = Tr(L"A file import is still running. Wait for it to finish first.");
                continue;
            }
            if (h.focus == 3) {
                h.page = bandit::Home;
                if (ConfirmWipe(window, renderer, state)) {
                    WipeEverything(renderer, state);
                    return DashboardExit::Wiped;
                }
                state.showSettings = false;
                h.page = page;
                WaitForMenuKeysReleased(window, renderer, state);
            } else if (h.focus == 2)
                MeasureBandit(root, renderer, state);
            else if (!h.sizes[h.focus + 2])
                h.note = Tr(L"Nothing to clear.");
            else if (h.confirm == h.focus) {
                StopRemoteFileServer();
                MeasureBandit(root, renderer, state, h.focus);
                h.confirm = -1;
            } else {
                h.confirm = h.focus;
                h.note = TrFormat(L"Press A again to clear {0} MB. B cancels.",
                                  {std::to_wstring((h.sizes[h.focus + 2] + 1048575) / 1048576)});
            }
            continue;
        }
        if (page == bandit::Downloads) {
            if (h.focus == 0)
                h.limit = shift(h.limit, 8);
            if (h.focus == 1)
                h.workers = shift(h.workers - 1, 8) + 1;
            if (h.focus == 2) {
                if (RemoteFileImportRunning()) {
                    h.note = Tr(L"A file import is still running. Wait for it to finish first.");
                    continue;
                }
                result = DashboardExit::Repair;
                break;
            }
        } else if (page == bandit::Style) {
            if (h.focus == 0) {
                auto all = themes::Themes();
                if (all.empty())
                    continue;
                int idx = 0;
                for (int i = 0; i < int(all.size()); ++i)
                    if (all[i].id == themes::CurrentId())
                        idx = i;
                if (!themes::SetTheme(all[shift(idx, int(all.size()))].id))
                    h.note = Tr(L"Could not save theme.");
            }
            if (h.focus == 1)
                h.accent = shift(h.accent, 7);
            if (h.focus == 2)
                h.wallpaper = shift(h.wallpaper, 5);
            if (h.focus == 3)
                h.dim = shift(h.dim, 6);
            if (h.focus == 4)
                h.compact = 1 - h.compact;
            if (h.focus == 5)
                h.blur = shift(h.blur, 5);
            if (h.focus == 6 || h.focus == 7) {
                std::wstring code =
                    h.focus == 7 ? L"BL1-bandit-00100" : TrimWhitespace(bandit::Read(root + L"\\themes\\code.txt"));
                if (!bandit::Apply(h, code, true)) {
                    h.note = Tr(L"Check code.txt and make sure the theme is installed.");
                    continue;
                }
                h.note = Tr(L"Appearance saved.");
            }
            if (h.wallpaper >= 3 && h.background.empty())
                h.note = Tr(L"Upload background.png in Remote Files > Themes to use this background.");
        }
        if (!bandit::SaveOptions(h, root))
            h.note = Tr(L"Could not save changes.");
    }
    if (page == bandit::Welcome)
        bandit::SaveOptions(h, root);
    WaitForMenuKeysReleased(window, renderer, state);
    state.showMainMenu = true;
    h.page = bandit::Home;
    h.openedAt = GetTickCount64();
    LauncherMouseInstance().TakeContext();
    h.note.clear();
    h.confirm = -1;
    return result;
}
