void DrawMainMenu(const AuthUiState& s) {
    DrawDashboard(s);
}

void DrawDashboard(const AuthUiState& s) {
    using namespace bandit;
    using D2D1::RectF;
    const auto& h = s.hub;
    const float sx = width_ / 1920, sy = height_ / 1080;
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy));
    auto hit = [&](int id, D2D1_RECT_F r) {
        D2D1_RECT_F bounds = RectF(r.left * sx, r.top * sy, r.right * sx, r.bottom * sy);
        if (h.page == Home)
            mainMenuRects_[id] = bounds;
        else
            RegisterHit(id < 0 ? launchhit::kBack : 9000 + id, bounds);
    };
    auto label = [&](const std::wstring& str, IDWriteTextFormat* font, float x, float y, float w, float height,
                     ID2D1Brush* ink) { DrawText(str.c_str(), font, RectF(x, y, x + w, y + height), ink); };
    auto* bodyFont = tvBody_.Get();
    auto* bold = rowLargeFormat_.Get();
    auto* heading = titleFormat_.Get();
    auto* ink = h.accent ? MakeBrush(0x10131A) : onLight_;
    auto panel = [&](D2D1_RECT_F r, bool selected = false) {
        FillRound(r, selected ? raised_ : surface_, 18);
        StrokeRound(r, selected ? accent_ : line_, 18, selected ? 3.f : 1.f);
    };
    auto bar = [&](float x, float y, float w, float ratio, ID2D1Brush* color) {
        FillRound(RectF(x, y, x + w, y + 10), line_, 5);
        if (ratio > 0)
            FillRound(RectF(x, y, x + w * (std::min)(ratio, 1.f), y + 10), color, 5);
    };
    auto graph = [&](float x, float y, float w, float height, bool compact) {
        unsigned peak = (std::max)(1u, *std::max_element(h.week.begin(), h.week.end()));
        const wchar_t* days[] = {Tr(L"Sun"), Tr(L"Mon"), Tr(L"Tue"), Tr(L"Wed"), Tr(L"Thu"), Tr(L"Fri"), Tr(L"Sat")};
        for (int i = 0; i < 7; ++i) {
            float left = x + i * w / 7, top = y + height - (std::max)(5.f, height * h.week[i] / peak);
            float gap = compact ? 4.f : 20.f;
            FillRound(RectF(left + gap, top, left + w / 7 - gap, y + height),
                      h.week[i] ? (i == 6 ? accent_ : MakeBrush(pal_.accent, 0.56f)) : line_, 5);
            if (!compact) {
                label(days[(h.weekday + i + 1) % 7], tvCenter_.Get(), left, y + height + 10, w / 7, 40, muted_);
                if (h.week[i])
                    label(Duration(h.week[i]), tvCenter_.Get(), left, top - 42, w / 7, 40, text_);
            }
        }
    };
    auto backdrop = [&] {
        DrawScreenshots(RectF(0, 0, 1920, 1080), h.wallpaper, h.blur, h.background);
        FillGradient(RectF(0, 0, 1920, 1080), pal_.bg, 0.93f, 0.06f, false, 0.34f, 0.68f);
        FillGradient(RectF(0, 0, 1920, 360), pal_.bg, 0.97f, 0.f, true, 0.48f, 0.7f);
        FillGradient(RectF(0, 440, 1920, 1080), pal_.bg, 0.f, 1.f, true, 0.74f, 0.94f);
        if (h.dim)
            FillRound(RectF(0, 0, 1920, 1080), MakeBrush(pal_.bg, 0.12f * h.dim), 0);
    };
    auto pad = [&](float x, const wchar_t* key, UINT32 color, const wchar_t* caption, float w) {
        FillCircle(x + 24, 971, 24, MakeBrush(0x101214));
        StrokeRound(RectF(x + 1, 948, x + 47, 994), MakeBrush(color), 23, 3);
        label(key, tvCenter_.Get(), x, 946, 48, 48, MakeBrush(color));
        label(caption, bodyFont, x + 64, 939, w - 64, 62, text_);
    };
    auto ring = [&](D2D1_RECT_F r) {
        StrokeRound(RectF(r.left - 6, r.top - 6, r.right + 6, r.bottom + 6), MakeBrush(pal_.bg), 16, 11);
        StrokeRound(RectF(r.left - 7, r.top - 7, r.right + 7, r.bottom + 7), text_, 16, 5);
    };
    auto button = [&](int id, float x, float y, float w, const wchar_t* glyph, const wchar_t* caption,
                      bool warn = false) {
        bool focus = (h.page == Home ? s.selectedMenuIndex : h.focus) == id;
        auto r = RectF(x, y, x + w, y + 84);
        hit(id, r);
        FillRound(r, focus ? (warn ? danger_ : accent_) : (warn ? dangerSoft_ : raised_), 14);
        if (focus)
            ring(r);
        auto* fg = focus ? (warn ? MakeBrush(0x101214) : ink) : (warn ? danger_ : text_);
        DrawIcon(glyph, RectF(x + 18, y, x + 62, y + 84), fg);
        label(caption, rowLargeFormat_.Get(), x + 72, y, w - 82, 84, fg);
    };
    if (s.showSettings) {
        label(Tr(L"Settings"), tvTitle_.Get(), 102, 66, 1620, 92, text_);
        const bool curse = s.settingsModSource == ModSource::CurseForge;
        const wchar_t* captions[] = {Tr(L"Send crash reports and usage stats"),
                                     Tr(L"Reset the reporting id"),
                                     Tr(L"Mod download source"),
                                     Tr(L"Check for new versions"),
                                     Tr(L"Language"),
                                     Tr(L"Theme"),
                                     Tr(L"Delete everything")};
        const std::wstring values[] = {s.settingsReportingOn ? Tr(L"On") : Tr(L"Off"),
                                       L"",
                                       curse ? L"CurseForge" : L"Modrinth",
                                       s.settingsUpdateCheckOn ? Tr(L"On") : Tr(L"Off"),
                                       s.settingsLanguageName,
                                       s.settingsThemeName,
                                       L""};
        int focus = std::clamp(s.settingsSelected, 0, 6);
        for (int i = 0; i < 7; ++i) {
            float top = 188 + 101.f * i;
            auto r = RectF(106, top, 1038, top + 82);
            bool sel = i == focus;
            FillRound(r, sel ? accent_ : surface_, 10);
            if (sel)
                ring(r);
            RegisterHit(launchhit::kSettingsRowBase + i, RectF(r.left * sx, r.top * sy, r.right * sx, r.bottom * sy));
            auto* fg = sel ? ink : (i == 6 ? danger_ : text_);
            label(captions[i], bold, 134, top, 658, 82, fg);
            if (values[i].empty())
                DrawIcon(i == 6 ? L"\uE74D" : L"\uE72C", RectF(936, top, 1012, top + 82), fg, true);
            else
                label(values[i], tvRight_.Get(), 720, top, 282, 82, sel ? ink : accent_);
        }
        std::wstring detail;
        switch (focus) {
        case 0:
            detail =
                s.settingsConfigured
                    ? Tr(L"Reports use a random id and include launcher and Minecraft versions, loader details, launch "
                         L"stage, memory totals and a mod list hash. Mod jar names and project ids can be sent when a "
                         L"crash needs them. A crash trace can include exception text and Java class names. The "
                         L"launcher does not add your account, gamertag, worlds or access token. Common user and app "
                         L"storage paths are scrubbed. The id stays the same until it is reset.")
                    : Tr(L"No reporting server is configured on this install, so nothing can be sent either way.");
            break;
        case 1:
            detail = s.settingsInstallId;
            break;
        case 2:
            detail = curse ? (s.settingsCurseForgeKeyHint.empty()
                                  ? std::wstring(
                                        Tr(L"No API key set. Scan the code to make one, then add it in Remote Files."))
                                  : TrFormat(L"API key saved ({0}).", {s.settingsCurseForgeKeyHint}))
                           : std::wstring(Tr(L"Modrinth needs no key. Switch to CurseForge to browse there instead."));
            break;
        case 3:
            detail = Tr(L"Asks GitHub which version is newest when the launcher opens. Nothing about you is sent.");
            break;
        case 4:
            detail = Tr(L"Anything that is not translated yet stays in English.");
            break;
        case 5:
            detail = Tr(L"Make your own by adding a theme file to the themes folder in Remote Files.");
            break;
        case 6:
            detail =
                Tr(L"Removes every profile, world, mod, download and setting from this console, and signs you out.");
            break;
        }
        label(detail, tvWrap_.Get(), 1100, 192, 714, 706, focus == 6 ? danger_ : text_);
        if (focus == 2 && curse && s.settingsCurseForgeKeyHint.empty()) {
            if (curseForgeKeyQr_.empty())
                curseForgeKeyQr_ = GenerateLoginQrMatrix(modsource::kCurseForgeKeyUrl);
            FillRound(RectF(1100, 446, 1460, 806), MakeBrush(0xFFFFFF), 14);
            DrawQr(curseForgeKeyQr_, RectF(1122, 468, 1438, 784));
        }
        RegisterHit(launchhit::kBack, RectF(96 * sx, 930 * sy, 318 * sx, 1008 * sy));
        pad(106, L"B", 0xFF7A79, Tr(L"Back"), 214);
        if (s.settingsNote.empty())
            pad(340, L"A", 0x83E875, Tr(L"Select"), 360);
        else
            label(s.settingsNote, tvBody_.Get(), 340, 931, 1460, 80, accent_);
    } else if (h.page == Home) {
        backdrop();
        const int focus = std::clamp(s.selectedMenuIndex, 0, kMainMenuItems - 1);
        const bool manage = focus >= RowLength;
        const int first = manage ? RowLength : 0;
        mainMenuRectCount_ = kMainMenuItems;
        for (auto& r : mainMenuRects_)
            r = {};
        DrawIconTile(GetExecutableDir() + L"\\Assets\\Square150x150Logo.png", RectF(104, 77, 176, 149), 8, L"\uE80F");
        label(L"Bandit Launcher", bold, 198, 76, 410, 72, text_);
        auto shoulder = [&](float x, const wchar_t* key) {
            auto r = RectF(x, 90, x + 76, 134);
            FillRound(r, text_, 10);
            label(key, tvCenter_.Get(), x, 87, 76, 48, MakeBrush(pal_.bg));
        };
        shoulder(646, L"LB");
        shoulder(1198, L"RB");
        for (int i = 0; i < 2; ++i) {
            float x = 754 + i * 216.f;
            bool active = manage == bool(i);
            label(i ? Tr(L"Manage") : Tr(L"Home"), tvCenter_.Get(), x, 75, 196, 72, active ? text_ : muted_);
            if (active)
                FillRound(RectF(x + 40, 147, x + 156, 154), accent_, 3);
            RegisterHit(i ? ManageTabHit : HomeTabHit, RectF(x * sx, 70 * sy, (x + 196) * sx, 160 * sy));
        }
        label(h.user.empty() ? s.title : h.user, tvRight_.Get(), 1320, 76, 396, 72, text_);
        DrawIconTile(h.avatar, RectF(1744, 77, 1816, 149), 36, L"\uE77B");
        const wchar_t* titles[] = {Tr(L"Play"),
                                   Tr(L"Mods"),
                                   Tr(L"Activity"),
                                   Tr(L"Remote Files"),
                                   s.updateAvailable ? Tr(L"Update available") : Tr(L"What's new"),
                                   Tr(L"Appearance"),
                                   Tr(L"Downloads"),
                                   Tr(L"Storage"),
                                   Tr(L"Settings"),
                                   Tr(L"Sign out")};
        const wchar_t* icons[] = {L"\uE768", L"\uE74C", L"\uE9D2", L"\uE838", L"\uE946",
                                  L"\uE790", L"\uE896", L"\uEDA2", L"\uE713", L"\uE7E8"};
        std::wstring title = titles[focus], subtitle;
        switch (focus) {
        case Play:
            title = h.profile.empty() ? s.detail : h.profile;
            subtitle = h.version.empty() ? s.status : h.version;
            break;
        case Mods:
            subtitle = Tr(L"Browse mods, packs and shaders or edit your profiles.");
            break;
        case Stats:
            subtitle = TrFormat(L"{0} played across {1} launches", {Duration(h.seconds), std::to_wstring(h.launches)});
            break;
        case Files:
            subtitle = Tr(L"Move worlds, mods and screenshots between devices.");
            break;
        case News:
            subtitle = s.updateAvailable && !h.newest.empty() ? TrFormat(L"Bandit {0} is available", {h.newest})
                                                              : Tr(L"See the latest changes to Bandit Launcher.");
            break;
        case Looks:
            subtitle = Tr(L"Choose a theme, background and accent color.");
            break;
        case Network:
            subtitle = Tr(L"Set download limits, check history or repair game files.");
            break;
        case Space:
            subtitle = s.storageTotalBytes
                           ? TrFormat(L"{0} free", {StorageSizeText(s.storageTotalBytes - s.storageUsedBytes)})
                           : Tr(L"Manage files");
            break;
        case Settings:
            subtitle = Tr(L"Language, updates and launcher preferences");
            break;
        case Logout:
            subtitle = TrFormat(L"Signed in as {0}", {h.user});
            break;
        }
        float y = h.compact ? 386.f : 320.f;
        if (focus == Play) {
            FillCircle(116, y + 12, 9, ok_);
            label(Tr(L"Active profile"), bodyFont, 144, y - 18, 930, 60, text_);
        }
        auto* hero = MeasureWidth(title.c_str(), tvHero_.Get()) > 1610 ? tvTitle_.Get() : tvHero_.Get();
        label(title, hero, 102, y + 42, 1690, 126, text_);
        label(subtitle, rowLargeFormat_.Get(), 108, y + 184, 1700, 64, text_);
        for (int col = 0; col < RowLength; ++col) {
            int id = first + col;
            bool sel = focus == id;
            float x = 108 + 346.f * col, top = h.compact ? 728.f : 640.f;
            float lift = sel ? 8.f : 0.f;
            auto r = RectF(x, top - lift, x + 320, 876 + lift);
            hit(id, r);
            auto* fg = sel ? ink : text_;
            FillRound(r, sel ? accent_ : MakeBrush(pal_.surface, 0.96f), 12);
            if (sel)
                ring(r);
            if (id == News && s.updateAvailable)
                FillCircle(x + 284, r.top + 36, 11, sel ? ink : accent_);
            if (!h.compact)
                label(icons[id], tvGlyph_.Get(), x + 22, r.top + 30, 86, 96, sel ? ink : accent_);
            else
                DrawIcon(icons[id], RectF(x + 22, r.top + 12, x + 72, r.top + 70), sel ? ink : accent_, true);
            auto* font = MeasureWidth(titles[id], bold) > 268 ? tvBody_.Get() : bold;
            label(titles[id], font, x + 28, r.bottom - 91, 272, 74, fg);
        }
        if (!h.note.empty())
            label(h.note, bold, 106, 938, 1692, 66, text_);
        else {
            pad(106, L"A", 0x83E875, focus == Play ? Tr(L"Play") : Tr(L"Select"), 250);
            pad(356, L"X", 0x74B6FF, Tr(L"Profiles"), 300);
            pad(656, L"Y", 0xFFDB56, Tr(L"Next profile"), 416);
            if (focus != Play)
                pad(1072, L"B", 0xFF7A79, Tr(L"Back"), 280);
        }
    } else {
        if (h.page == Style || h.page == Welcome)
            backdrop();
        const wchar_t* titles[] = {L"",
                                   Tr(L"Activity"),
                                   Tr(L"Appearance"),
                                   Tr(L"Storage"),
                                   Tr(L"Downloads"),
                                   Tr(L"Downloading Minecraft files"),
                                   Tr(L"Welcome to Bandit"),
                                   Tr(L"Switch profile")};
        label(titles[h.page], tvTitle_.Get(), 102, 66, 1630, 92, text_);
        auto row = [&](int i, float y, const wchar_t* caption, const std::wstring& value) {
            bool focus = h.focus == i;
            auto r = RectF(106, y, 988, y + 74);
            hit(i, r);
            FillRound(r, focus ? accent_ : surface_, 9);
            if (focus)
                ring(r);
            label(caption, bold, 132, y, 464, 74, focus ? ink : text_);
            label(value, tvRight_.Get(), 604, y, 320, 74, focus ? ink : accent_);
            if (!value.empty()) {
                DrawIcon(L"\uE76B", RectF(548, y, 598, y + 74), focus ? ink : muted_);
                DrawIcon(L"\uE76C", RectF(932, y, 982, y + 74), focus ? ink : muted_);
            }
        };
        if (h.page == Activity) {
            const wchar_t* heads[] = {Tr(L"Time in Minecraft"), Tr(L"Launches"), Tr(L"Most played profile")};
            std::wstring best = Tr(L"No sessions yet");
            if (!h.recent.empty())
                best = std::max_element(h.recent.begin(), h.recent.end(), [](const Entry& a, const Entry& b) {
                           return a.seconds < b.seconds;
                       })->name;
            std::wstring data[] = {Duration(h.seconds), std::to_wstring(h.launches), best};
            for (int i = 0; i < 3; ++i) {
                float x = 96 + i * 582.f;
                panel(RectF(x, 206, x + 564, 390));
                label(heads[i], bodyFont, x + 32, 226, 500, 48, muted_);
                label(data[i], heading, x + 32, 282, 500, 84, text_);
            }
            panel(RectF(96, 418, 1196, 920));
            label(Tr(L"Last seven days"), bold, 130, 442, 700, 54, text_);
            graph(122, 564, 1048, 268, false);
            panel(RectF(1218, 418, 1824, 920));
            label(Tr(L"Milestones"), bold, 1252, 442, 530, 54, text_);
            const wchar_t* names[] = {Tr(L"First launch"), Tr(L"Ten launches"), Tr(L"Marathon"), Tr(L"Centurion")};
            const wchar_t* goals[] = {Tr(L"Start Minecraft"), Tr(L"Start 10 sessions"), Tr(L"Play for 24 hours"),
                                      Tr(L"Play for 100 hours")};
            bool earned[] = {h.launches > 0, h.launches >= 10, h.seconds >= 86400, h.seconds >= 360000};
            for (int i = 0; i < 4; ++i) {
                float y = 520 + i * 94.f;
                FillCircle(1284, y + 36, 31, earned[i] ? accentSoft_ : line_);
                DrawIcon(earned[i] ? L"\uE735" : L"\uE72E", RectF(1253, y + 5, 1315, y + 67),
                         earned[i] ? accent_ : muted_, true);
                label(names[i], rowLargeFormat_.Get(), 1340, y, 432, 36, text_);
                label(goals[i], bodyFont, 1340, y + 36, 432, 36, muted_);
            }
        } else if (h.page == Style) {
            const wchar_t* backgrounds[] = {Tr(L"Slideshow"), Tr(L"Still"), Tr(L"Solid"), Tr(L"Custom PNG"),
                                            Tr(L"Moving PNG")};
            const wchar_t* accents[] = {Tr(L"Theme default"), Tr(L"Apricot"), Tr(L"Mint"), Tr(L"Sky"),
                                        Tr(L"Lilac"),         Tr(L"Rose"),    Tr(L"Honey")};
            row(0, 184, Tr(L"Theme"), h.theme);
            row(1, 276, Tr(L"Accent color"), accents[h.accent]);
            row(2, 368, Tr(L"Background"), backgrounds[h.wallpaper]);
            row(3, 460, Tr(L"Background dimming"), std::to_wstring(h.dim * 12) + L"%");
            row(4, 552, Tr(L"Layout"), h.compact ? Tr(L"Compact") : Tr(L"Standard"));
            row(5, 644, Tr(L"Background blur"), std::to_wstring(h.blur * 3) + L" px");
            row(6, 736, Tr(L"Import theme code"), L"");
            row(7, 828, Tr(L"Reset appearance"), L"");
            panel(RectF(1060, 184, 1814, 902));
            label(Tr(L"Current palette"), bold, 1100, 224, 670, 66, text_);
            for (int i = 0; i < 7; ++i) {
                float x = 1140 + i * 96.f;
                FillCircle(x, 363, 32, i ? MakeBrush(Accent(i, 0)) : MakeBrush(themes::Current().accent));
                if (i == h.accent)
                    StrokeRound(RectF(x - 40, 323, x + 40, 403), text_, 40, 5);
            }
            label(Tr(L"Theme code"), bodyFont, 1100, 450, 642, 54, muted_);
            label(h.code, monoLargeFormat_.Get(), 1100, 522, 680, 64, accent_);
            std::wstring help = Tr(L"Use the D-pad to change a setting. Bandit saves each change automatically.");
            if (h.focus == 2 || h.focus == 5)
                help =
                    TrFormat(L"For this profile, upload banner-{0}.png or avatar-{0}.png.", {SafeFileName(h.profile)});
            if (h.focus == 6)
                help =
                    Tr(L"Save the shared code in code.txt. Upload it in Remote Files under Themes, then press A here.");
            if (h.focus == 7)
                help =
                    Tr(L"Restore the Bandit theme and default home screen. Your uploaded files stay on this console.");
            label(help, tvWrap_.Get(), 1100, 642, 668, 226, text_);
        } else if (h.page == Storage) {
            unsigned long long sum = 0;
            for (auto bytes : h.sizes)
                sum += bytes;
            panel(RectF(96, 206, 1120, 920));
            label(h.scanning ? Tr(L"Measuring files...") : TrFormat(L"{0} in Bandit", {StorageSizeText(sum)}), heading,
                  136, 240, 928, 76, text_);
            ID2D1Brush* colors[] = {accent_, MakeBrush(0x78A9F5), MakeBrush(0x77CFAC), MakeBrush(0xB09DE8), muted_};
            const wchar_t* categories[] = {Tr(L"Profiles and worlds"), Tr(L"Minecraft and Java"), Tr(L"Shader cache"),
                                           Tr(L"Previous logs"), Tr(L"Other launcher files")};
            float pos = 136;
            for (int i = 0; i < 5; ++i) {
                float width = sum ? 944.f * float(double(h.sizes[i]) / sum) : 0;
                if (width > 1)
                    FillRound(RectF(pos, 354, pos + width - 1, 384), colors[i], 0);
                pos += width;
                float y = 430 + 87.f * i;
                FillCircle(152, y + 30, 10, colors[i]);
                label(categories[i], tvBody_.Get(), 190, y, 626, 60, text_);
                label(h.scanning ? L"..." : StorageSizeText(h.sizes[i]), tvRight_.Get(), 824, y, 252, 60, muted_);
            }
            label(Tr(L"Free up space"), bold, 1172, 212, 630, 56, text_);
            button(0, 1172, 298, 652, L"\uE74D", Tr(L"Clear shader cache"));
            button(1, 1172, 412, 652, L"\uE74D", Tr(L"Clear previous logs"));
            button(2, 1172, 526, 652, L"\uE72C", Tr(L"Measure again"));
            label(Tr(L"Shaders rebuild when you play. Your worlds stay on this console."), tvWrap_.Get(), 1174, 628,
                  642, 124, muted_);
            button(3, 1172, 764, 652, L"\uE74D", Tr(L"Delete everything"), true);
            label(Tr(L"Includes all worlds, profiles and settings."), bodyFont, 1174, 854, 646, 64, danger_);
        } else if (h.page == Downloads) {
            row(0, 214, Tr(L"Bandwidth limit"), h.limit ? Rate(h.limit) : Tr(L"Unlimited"));
            row(1, 328, Tr(L"Parallel downloads"), std::to_wstring(h.workers));
            button(2, 106, 466, 882, L"\uE72C", Tr(L"Repair downloads"));
            label(Tr(L"Launch Minecraft and verify the files for your active profile. Missing or damaged files will "
                     L"download again."),
                  tvWrap_.Get(), 106, 608, 864, 222, muted_);
            panel(RectF(1040, 214, 1824, 894));
            label(Tr(L"Recent transfers"), bold, 1080, 250, 700, 58, text_);
            if (h.history.empty())
                label(Tr(L"No runtime downloads yet."), bodyFont, 1080, 350, 700, 60, muted_);
            for (size_t i = 0; i < h.history.size() && i < 6; ++i) {
                float y = 336 + 84.f * i;
                DrawIcon(L"\uE73E", RectF(1078, y, 1132, y + 58), ok_);
                label(h.history[i], bodyFont, 1146, y, 640, 58, text_);
            }
        } else if (h.page == Transfer) {
            panel(RectF(96, 218, 1824, 902));
            label(h.paused ? Tr(L"Paused") : s.detail, bold, 142, 256, 1080, 54, text_);
            label(TrFormat(L"{0} files left", {std::to_wstring(h.pending)}), tvRight_.Get(), 1250, 256, 526, 54,
                  muted_);
            bar(142, 348, 1634, s.progress, accent_);
            label(StorageSizeText(h.speed) + L"/s", heading, 142, 414, 620, 76, text_);
            label(h.speed && !h.paused
                      ? TrFormat(L"About {0} seconds left", {std::to_wstring((h.remaining + h.speed - 1) / h.speed)})
                      : Tr(L"Waiting for data"),
                  tvRight_.Get(), 916, 414, 860, 76, muted_);
            auto peak = 1ull;
            for (auto v : h.samples)
                peak = (std::max)(peak, v);
            for (size_t i = 0; i < h.samples.size(); ++i) {
                float x = 142 + 34.f * i;
                FillRound(RectF(x, 818 - (std::max)(4.f, 254.f * float(double(h.samples[i]) / peak)), x + 27, 818),
                          accent_, 5);
            }
            label(h.nextFile, bodyFont, 500, 934, 1320, 70, muted_);
            hit(0, RectF(96, 930, 452, 1008));
            pad(106, L"A", 0x83E875, h.paused ? Tr(L"Resume") : Tr(L"Pause"), 372);
        } else if (h.page == Switcher) {
            int total = int(h.profiles.size());
            int start = std::clamp(h.focus - 2, 0, (std::max)(0, total - 5));
            for (int i = start; i < total && i < start + 5; ++i) {
                float y = 202 + (i - start) * 144.f;
                auto r = RectF(106, y, 1814, y + 116);
                bool focus = i == h.focus;
                auto* fg = focus ? ink : text_;
                FillRound(r, focus ? accent_ : surface_, 12);
                if (focus)
                    ring(r);
                hit(i, r);
                DrawIcon(L"\uE7FC", RectF(124, y, 208, y + 116), fg, true);
                label(h.profiles[i].name, heading, 232, y + 28, 630, 72, fg);
                auto recent = std::find_if(h.recent.begin(), h.recent.end(),
                                           [&](const auto& entry) { return entry.id == h.profiles[i].id; });
                label(recent == h.recent.end() ? h.profiles[i].target : recent->target, tvRight_.Get(), 900, y, 868,
                      116, focus ? ink : muted_);
            }
            label(std::to_wstring(h.focus + 1) + L" / " + std::to_wstring(total), tvRight_.Get(), 1400, 938, 414, 66,
                  muted_);
        } else if (h.page == Welcome) {
            label(Tr(L"Ready to play?"), tvHero_.Get(), 100, 274, 1690, 152, text_);
            label(Tr(L"Press X to choose a profile, then A to play. Use LB and RB to find storage, downloads and "
                     L"appearance."),
                  tvWrap_.Get(), 106, 480, 928, 200, text_);
            hit(0, RectF(104, 926, 620, 1010));
            pad(106, L"A", 0x83E875, Tr(L"Go to home"), 520);
        }
        if (h.page != Transfer && h.page != Welcome) {
            hit(-1, RectF(96, 930, 318, 1008));
            pad(106, L"B", 0xFF7A79, Tr(L"Back"), 218);
            if (!h.note.empty())
                label(h.note, bodyFont, 340, 935, 1460, 70, accent_);
            else if (h.page == Activity)
                label(Tr(L"Time includes startup and is saved locally."), bodyFont, 340, 935, 1400, 70, muted_);
            else {
                pad(340, L"A", 0x83E875, h.page == Switcher ? Tr(L"Use profile") : Tr(L"Select"), 470);
                if ((h.page == Style && h.focus < 6) || (h.page == Downloads && h.focus < 2))
                    label(Tr(L"Left / Right   Change"), bodyFont, 722, 935, 940, 70, text_);
            }
        }
    }
    if (h.openedAt && !offscreen_) {
        float t = (std::min)(1.f, float(GetTickCount64() - h.openedAt) / 175.f);
        if (t < 1)
            FillRound(RectF(0, 0, 1920, 1080), MakeBrush(pal_.bg, 0.6f * (1 - t) * (1 - t)), 0);
    }
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
}
