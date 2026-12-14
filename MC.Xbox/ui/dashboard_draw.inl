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
    auto* bodyFont = smallMid_.Get();
    auto* bold = rowStrongFormat_.Get();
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
    auto button = [&](int id, float x, float y, float w, const wchar_t* glyph, const wchar_t* caption,
                      bool warn = false) {
        bool focus = (h.page == Home ? s.selectedMenuIndex : h.focus) == id;
        auto r = RectF(x, y, x + w, y + 70);
        hit(id, r);
        FillRound(r, focus ? (warn ? danger_ : accent_) : (warn ? dangerSoft_ : raised_), 14);
        auto* fg = focus ? ink : (warn ? danger_ : text_);
        DrawIcon(glyph, RectF(x + 18, y, x + 62, y + 70), fg);
        label(caption, buttonFormat_.Get(), x + 72, y, w - 82, 70, fg);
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
                label(days[(h.weekday + i + 1) % 7], centerFormat_.Get(), left, y + height + 10, w / 7, 40, muted_);
                if (h.week[i])
                    label(Duration(h.week[i]), pillFormat_.Get(), left, top - 42, w / 7, 40, text_);
            }
        }
    };
    auto backdrop = [&] {
        DrawScreenshots(RectF(0, 0, 1920, 1080), h.wallpaper, h.blur, h.background);
        FillGradient(RectF(0, 0, 1920, 1080), pal_.bg, 0.97f, 0.f, false, 0.25f, 0.84f);
        FillGradient(RectF(0, 0, 1920, 340), pal_.bg, 0.84f, 0.f, true);
        FillGradient(RectF(0, 440, 1920, 1080), pal_.bg, 0.f, 1.f, true, 0.6f, 0.90f);
        if (h.dim)
            FillRound(RectF(0, 0, 1920, 1080), MakeBrush(pal_.bg, 0.12f * h.dim), 0);
    };
    if (h.page == Home) {
        backdrop();
        const int n = (std::min)(3, static_cast<int>(h.recent.size()));
        mainMenuRectCount_ = 10 + n;
        DrawIconTile(GetExecutableDir() + L"\\Assets\\Square150x150Logo.png", RectF(96, 70, 158, 132), 12, L"\uE80F");
        label(L"BANDIT LAUNCHER", buttonFormat_.Get(), 180, 70, 340, 62, text_);
        button(News, 1084, 68, 280, L"\uE946", s.updateAvailable ? Tr(L"Update available") : Tr(L"What's new"));
        button(Settings, 1380, 68, 218, L"\uE713", Tr(L"Settings"));
        button(Logout, 1614, 68, 210, L"\uE7E8", Tr(L"Sign out"));
        if (s.updateAvailable && !h.newest.empty())
            label(TrFormat(L"Bandit {0} is available", {h.newest}), bodyFont, 96, 162, 960, 48, accent_);
        const auto user = h.user.empty() ? s.title : h.user;
        DrawIconTile(h.avatar, RectF(96, 246, 152, 302), 12, L"\uE77B");
        label(TrFormat(L"Welcome back, {0}", {user}), rowFormat_.Get(), 170, 246, 900, 56, text_);
        const auto& profile = h.profile.empty() ? s.detail : h.profile;
        auto* titleFont =
            MeasureWidth(profile.c_str(), heroFormat_.Get()) > 1020 ? rowLargeFormat_.Get() : heroFormat_.Get();
        label(profile, titleFont, 92, 315, 1020, 116, text_);
        FillCircle(106, 469, 8, ok_);
        label(h.version.empty() ? s.status : h.version, rowFormat_.Get(), 132, 443, 980, 52, text_);
        button(Play, 96, 548, 302, L"\uE768", Tr(L"Play"));
        button(Mods, 416, 548, 232, L"\uE74C", Tr(L"Mods"));
        button(Files, 666, 548, 270, L"\uE838", Tr(L"Remote Files"));
        if (n) {
            panel(RectF(1240, 224, 1824, 624));
            label(Tr(L"Recently played"), bold, 1274, 243, 496, 58, text_);
            for (int i = 0; i < n; ++i) {
                auto& p = h.recent[i];
                float y = 312 + i * 98.f;
                auto r = RectF(1258, y, 1806, y + 90);
                hit(Recent1 + i, r);
                bool sel = s.selectedMenuIndex == Recent1 + i;
                if (sel)
                    FillRound(r, accentSoft_, 12);
                if (sel)
                    StrokeRound(r, accent_, 12, 2);
                FillRound(RectF(1276, y + 14, 1338, y + 76), MakeBrush(Accent(1 + i, pal_.accent), 0.16f), 12);
                DrawIcon(L"\uE7FC", RectF(1276, y + 14, 1338, y + 76), MakeBrush(Accent(1 + i, pal_.accent)));
                label(p.name, buttonFormat_.Get(), 1358, y + 5, 382, 42, text_);
                label(p.target, bodyFont, 1358, y + 44, 382, 36, muted_);
                DrawIcon(L"\uE76C", RectF(1740, y, 1798, y + 90), sel ? accent_ : muted_);
            }
        }
        label(Tr(L"Your launcher"), bold, 96, 678, 420, 52, text_);
        const int tiles[] = {Stats, Looks, Space, Network};
        const wchar_t* names[] = {Tr(L"Activity"), Tr(L"Appearance"), Tr(L"Storage"), Tr(L"Downloads")};
        const wchar_t* icons[] = {L"\uE9D2", L"\uE790", L"\uEDA2", L"\uE896"};
        const std::wstring values[] = {
            Duration(h.seconds), h.theme.empty() ? themes::CurrentName() : h.theme,
            s.storageTotalBytes ? TrFormat(L"{0} free", {StorageSizeText(s.storageTotalBytes - s.storageUsedBytes)})
                                : Tr(L"Manage files"),
            h.limit ? Rate(h.limit) : Tr(L"Unlimited")};
        for (int i = 0; i < 4; ++i) {
            float x = 96 + i * 437.f, y = h.compact ? 810.f : 750.f;
            auto r = RectF(x, y, x + 417, 950);
            bool sel = s.selectedMenuIndex == tiles[i];
            hit(tiles[i], r);
            panel(r, sel);
            DrawIcon(icons[i], RectF(x + 22, y + 20, x + 60, y + 70), accent_, true);
            label(names[i], bold, x + 76, y + 20, 326, 50, text_);
            label(values[i], bodyFont, x + 30, y + 72, 360, 44, muted_);
            if (h.compact)
                continue;
            if (i == 0)
                graph(x + 26, y + 127, 360, 43, true);
            if (i == 1)
                for (int j = 0; j < 7; ++j)
                    FillCircle(x + 47 + j * 46.f, y + 151, 15, j ? MakeBrush(Accent(j, 0)) : accent_);
            if (i == 2 && s.storageTotalBytes) {
                float used = float(double(s.storageUsedBytes) / s.storageTotalBytes);
                bar(x + 30, y + 148, 357, used, used >= .9f ? danger_ : accent_);
            }
            if (i == 3)
                label(TrFormat(L"{0} parallel downloads", {std::to_wstring(h.workers)}), bodyFont, x + 30, y + 130, 365,
                      42, accent_);
        }
        label(h.note.empty() ? Tr(L"A  Select      D-pad  Navigate      X  Profiles      Y  Next profile") : h.note,
              bodyFont, 96, 966, 1650, 48, h.note.empty() ? muted_ : accent_);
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
        if (h.page != Transfer) {
            hit(-1, RectF(96, 78, 162, 144));
            FillRound(RectF(96, 78, 162, 144), raised_, 33);
            DrawIcon(L"\uE72B", RectF(96, 78, 162, 144), text_);
        }
        label(titles[h.page], heading, 184, 80, 1280, 70, text_);
        label(L"BANDIT LAUNCHER", valueFormat_.Get(), 1400, 80, 424, 64, muted_);
        auto row = [&](int i, float y, const wchar_t* caption, const std::wstring& value) {
            auto r = RectF(96, y, 978, y + 82);
            hit(i, r);
            panel(r, h.focus == i);
            label(caption, buttonFormat_.Get(), 126, y, 390, 82, text_);
            label(value, valueFormat_.Get(), 526, y, 374, 82, accent_);
            DrawIcon(L"\uE76C", RectF(914, y, 964, y + 82), muted_);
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
                label(names[i], buttonFormat_.Get(), 1340, y, 432, 36, text_);
                label(goals[i], bodyFont, 1340, y + 36, 432, 36, muted_);
            }
        } else if (h.page == Style) {
            const wchar_t* backgrounds[] = {Tr(L"Slideshow"), Tr(L"Still"), Tr(L"Solid"), Tr(L"Custom PNG"),
                                            Tr(L"Moving PNG")};
            const wchar_t* accents[] = {Tr(L"Theme default"), Tr(L"Apricot"), Tr(L"Mint"), Tr(L"Sky"),
                                        Tr(L"Lilac"),         Tr(L"Rose"),    Tr(L"Honey")};
            row(0, 214, Tr(L"Theme"), h.theme);
            row(1, 312, Tr(L"Accent color"), accents[h.accent]);
            row(2, 410, Tr(L"Background"), backgrounds[h.wallpaper]);
            row(3, 508, Tr(L"Background dimming"), std::to_wstring(h.dim * 12) + L"%");
            row(4, 606, Tr(L"Layout"), h.compact ? Tr(L"Compact") : Tr(L"Standard"));
            row(5, 704, Tr(L"Background blur"), std::to_wstring(h.blur * 3) + L" px");
            button(6, 96, 824, 396, L"\uE8AB", Tr(L"Import theme code"));
            button(7, 510, 824, 468, L"\uE777", Tr(L"Reset appearance"));
            panel(RectF(1060, 214, 1824, 906));
            label(Tr(L"Current palette"), bold, 1100, 244, 680, 56, text_);
            for (int i = 0; i < 7; ++i) {
                float x = 1140 + 92.f * i;
                FillCircle(x, 365, 30, i ? MakeBrush(Accent(i, 0)) : MakeBrush(themes::Current().accent));
                if (i == h.accent)
                    StrokeRound(RectF(x - 38, 327, x + 38, 403), text_, 38, 3);
            }
            label(Tr(L"Theme code"), bodyFont, 1100, 448, 664, 38, muted_);
            label(h.code, monoLargeFormat_.Get(), 1100, 496, 672, 60, accent_);
            label(Tr(L"Use Remote Files > Themes to upload code.txt, background.png or avatar.png. Custom files stay "
                     L"on this console."),
                  leadFormat_.Get(), 1100, 578, 652, 148, text_);
            label(TrFormat(L"For this profile, upload banner-{0}.png or avatar-{0}.png.", {SafeFileName(h.profile)}),
                  leadFormat_.Get(), 1100, 738, 652, 150, muted_);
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
                label(categories[i], rowFormat_.Get(), 190, y, 626, 60, text_);
                label(h.scanning ? L"..." : StorageSizeText(h.sizes[i]), valueFormat_.Get(), 824, y, 252, 60, muted_);
            }
            label(Tr(L"Free up space"), bold, 1172, 212, 630, 56, text_);
            button(0, 1172, 298, 652, L"\uE74D", Tr(L"Clear shader cache"));
            button(1, 1172, 388, 652, L"\uE74D", Tr(L"Clear previous logs"));
            button(2, 1172, 478, 652, L"\uE72C", Tr(L"Measure again"));
            label(Tr(L"Shaders rebuild when you play. Clearing old logs leaves your current logs and worlds intact."),
                  leadFormat_.Get(), 1174, 578, 642, 138, muted_);
            button(3, 1172, 736, 652, L"\uE74D", Tr(L"Delete everything"), true);
            label(Tr(L"Includes all worlds, profiles and settings."), bodyFont, 1174, 822, 646, 54, danger_);
        } else if (h.page == Downloads) {
            row(0, 214, Tr(L"Bandwidth limit"), h.limit ? Rate(h.limit) : Tr(L"Unlimited"));
            row(1, 312, Tr(L"Parallel downloads"), std::to_wstring(h.workers));
            button(2, 96, 442, 500, L"\uE72C", Tr(L"Repair downloads"));
            label(Tr(L"Launch Minecraft and verify the files for your active profile. Missing or damaged files will "
                     L"download again."),
                  leadFormat_.Get(), 96, 544, 840, 162, muted_);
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
            label(TrFormat(L"{0} files left", {std::to_wstring(h.pending)}), valueFormat_.Get(), 1250, 256, 526, 54,
                  muted_);
            bar(142, 348, 1634, s.progress, accent_);
            label(StorageSizeText(h.speed) + L"/s", heading, 142, 414, 620, 76, text_);
            label(h.speed && !h.paused
                      ? TrFormat(L"About {0} seconds left", {std::to_wstring((h.remaining + h.speed - 1) / h.speed)})
                      : Tr(L"Waiting for data"),
                  valueFormat_.Get(), 916, 414, 860, 76, muted_);
            auto peak = 1ull;
            for (auto v : h.samples)
                peak = (std::max)(peak, v);
            for (size_t i = 0; i < h.samples.size(); ++i) {
                float x = 142 + 34.f * i;
                FillRound(RectF(x, 818 - (std::max)(4.f, 254.f * float(double(h.samples[i]) / peak)), x + 27, 818),
                          accent_, 5);
            }
            label(h.nextFile, bodyFont, 500, 934, 1320, 70, muted_);
            button(0, 96, 934, 360, h.paused ? L"\uE768" : L"\uE769", h.paused ? Tr(L"Resume") : Tr(L"Pause"));
        } else if (h.page == Switcher) {
            int total = int(h.profiles.size());
            int start = std::clamp(h.focus - 3, 0, (std::max)(0, total - 7));
            for (int i = start; i < total && i < start + 7; ++i) {
                float y = 204 + (i - start) * 100.f;
                auto r = RectF(96, y, 1824, y + 86);
                panel(r, h.focus == i);
                hit(i, r);
                DrawIcon(L"\uE7FC", RectF(118, y, 196, y + 86), accent_, true);
                label(h.profiles[i].name, bold, 218, y, 670, 86, text_);
                label(h.profiles[i].target, valueFormat_.Get(), 902, y, 864, 86, muted_);
            }
            label(std::to_wstring(h.focus + 1) + L" / " + std::to_wstring(total), valueFormat_.Get(), 1400, 948, 424,
                  68, muted_);
        } else if (h.page == Welcome) {
            label(Tr(L"Pick up where you left off."), heroFormat_.Get(), 96, 290, 1710, 124, text_);
            label(Tr(L"Choose a recent profile to make it active, then press Play. Use Appearance to change your home "
                     L"screen and Storage to manage files."),
                  leadFormat_.Get(), 100, 478, 910, 200, text_);
            button(0, 98, 720, 396, L"\uE80F", Tr(L"Go to home"));
        }
        if (h.page != Transfer && h.page != Welcome) {
            const wchar_t* hint = (h.page == Storage || h.page == Switcher) ? Tr(L"B  Back      A  Select")
                                  : h.page == Activity ? Tr(L"B  Back      Time includes startup and is saved locally.")
                                                       : Tr(L"B  Back      A  Select      Left / Right  Change");
            label(h.note.empty() ? hint : h.note, bodyFont, 96, 948, 1728, 68, h.note.empty() ? muted_ : accent_);
        }
    }
    if (h.openedAt && !offscreen_) {
        float t = (std::min)(1.f, float(GetTickCount64() - h.openedAt) / 175.f);
        if (t < 1)
            FillRound(RectF(0, 0, 1920, 1080), MakeBrush(pal_.bg, 0.6f * (1 - t) * (1 - t)), 0);
    }
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
}
