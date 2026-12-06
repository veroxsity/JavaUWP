#include "mods_browser.h"
#include "i18n.h"

#include "modpack_io.h"
#include "auth_screen.h"
#include "compat_feed.h"
#include "curseforge.h"
#include "runtime_manager.h"
#include "http_client.h"
#include "launcher_common.h"
#include "launcher_mouse.h"
#include "launcher_ui.h"
#include "mod_source.h"
#include "mod_types.h"
#include "mods_ui_globals.h"
#include "profile_mods.h"
#include "profiles.h"

#include "third_party/miniz/miniz.h"

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Text.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <optional>
#include <map>
#include <regex>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

using i18n::Tr;
using i18n::TrFormat;

using namespace ABI::Windows::UI::Core;

static std::string ModrinthLoaderId(const std::wstring& loader) {
    std::wstring l = loader;
    for (auto& c : l) c = static_cast<wchar_t>(towlower(c));
    if (l == L"neoforge") return "neoforge";
    // cleanroom runs ordinary 1.12.2 forge mods
    if (l == L"forge" || l == L"cleanroom") return "forge";
    if (l == L"quilt") return "quilt";
    if (l == L"vanilla") return "";
    return "fabric";
}

static std::mutex g_modsSearchMutex;
static std::wstring g_modsSearchBuffer;
static int g_modsCaret = 0;
static bool g_modsSearchDirty = false;
static std::atomic<bool> g_modsSearchCapturing{false};
static std::atomic<bool> g_modsEditFocusRemoved{false};
static std::atomic<bool> g_modsSearchSubmit{false};

// GetNamedValue throws on a type mismatch, so each of these returns its default
static std::wstring JsonStringOrEmpty(const winrt::Windows::Data::Json::JsonObject& obj, const wchar_t* key) {
    using namespace winrt::Windows::Data::Json;
    if (!key || !obj.HasKey(key)) return {};
    try {
        const auto value = obj.GetNamedValue(key);
        if (value.ValueType() == JsonValueType::String) {
            return std::wstring(obj.GetNamedString(key).c_str());
        }
    } catch (...) {
    }
    return {};
}

static int JsonIntOrZero(const winrt::Windows::Data::Json::JsonObject& obj, const wchar_t* key) {
    using namespace winrt::Windows::Data::Json;
    if (!key || !obj.HasKey(key)) return 0;
    try {
        const auto value = obj.GetNamedValue(key);
        if (value.ValueType() == JsonValueType::Number) {
            return static_cast<int>(obj.GetNamedNumber(key));
        }
    } catch (...) {
    }
    return 0;
}

static bool JsonBoolOrFalse(const winrt::Windows::Data::Json::JsonObject& obj, const wchar_t* key) {
    using namespace winrt::Windows::Data::Json;
    if (!key || !obj.HasKey(key)) return false;
    try {
        const auto value = obj.GetNamedValue(key);
        if (value.ValueType() == JsonValueType::Boolean) {
            return obj.GetNamedBoolean(key);
        }
    } catch (...) {
    }
    return false;
}


static std::wstring ModIconCachePath(const std::wstring& runtimeRoot, const std::wstring& projectId) {
    return runtimeRoot + L"\\mod-icons\\" + SafeFileName(projectId) + L".img";
}

static const wchar_t kBanditPackId[] = L"__bandit_pack__";

struct BanditPackInfo {
    std::wstring name;
    std::wstring summary;
    std::wstring version;
    LaunchTarget target;
    int mods = 0;
};

static std::wstring BanditPackPath() {
    return GetExecutableDir() + L"\\runtime\\modpacks\\bandit-pack.mrpack";
}

static bool IsBanditPack(const ModCard& card) {
    return card.projectId == kBanditPackId;
}

static bool ReadBanditPackInfo(BanditPackInfo& info) {
    using namespace winrt::Windows::Data::Json;
    std::wstring text;
    if (!ReadZipTextFile(BanditPackPath(), "modrinth.index.json", text)) return false;
    try {
        const JsonObject root = JsonObject::Parse(winrt::hstring(text));
        info.name = JsonStringOrEmpty(root, L"name");
        info.summary = JsonStringOrEmpty(root, L"summary");
        info.version = JsonStringOrEmpty(root, L"versionId");
        if (root.HasKey(L"files") && root.GetNamedValue(L"files").ValueType() == JsonValueType::Array) {
            info.mods = static_cast<int>(root.GetNamedArray(L"files").Size());
        }
        const JsonObject deps = root.GetNamedObject(L"dependencies");
        info.target.minecraftVersion = JsonStringOrEmpty(deps, L"minecraft");
        static const std::pair<const wchar_t*, const wchar_t*> kLoaders[] = {
            { L"fabric-loader", L"fabric" },
            { L"quilt-loader", L"quilt" },
            { L"neoforge", L"neoforge" },
            { L"forge", L"forge" },
        };
        for (const auto& loader : kLoaders) {
            if (!deps.HasKey(loader.first)) continue;
            info.target.loader = loader.second;
            info.target.loaderVersion = JsonStringOrEmpty(deps, loader.first);
            break;
        }
    } catch (...) {
        return false;
    }
    return !info.name.empty() && !info.target.minecraftVersion.empty() && !info.target.loader.empty();
}

static bool FindBanditPackTarget(const std::vector<LaunchTarget>& catalog, LaunchTarget& out) {
    BanditPackInfo info;
    if (!ReadBanditPackInfo(info)) return false;
    bool found = false;
    for (const LaunchTarget& t : catalog) {
        if (t.minecraftVersion != info.target.minecraftVersion || t.loader != info.target.loader) continue;
        if (!found || t.loaderVersion == info.target.loaderVersion) {
            out = t;
            found = true;
        }
        if (t.loaderVersion == info.target.loaderVersion) break;
    }
    return found;
}

static void PinBanditPack(std::vector<ModCard>& cards, const std::wstring& query) {
    BanditPackInfo info;
    if (!ReadBanditPackInfo(info)) {
        WriteLogF(L"Bandit Pack missing or unreadable: %s", BanditPackPath().c_str());
        return;
    }
    ModCard card;
    card.projectId = kBanditPackId;
    card.slug = L"bandit-pack";
    card.title = info.name;
    card.description = info.summary;
    card.status = TrFormat(L"Made for Xbox  -  {0} mods", { std::to_wstring(info.mods) });
    card.iconPath = GetExecutableDir() + L"\\Assets\\Square150x150Logo.png";
    card.filePath = BanditPackPath();
    card.kind = ContentKind::Modpack;
    if (!query.empty() && ToLowerW(card.title + L" " + card.description).find(ToLowerW(query)) == std::wstring::npos) return;
    cards.insert(cards.begin(), card);
}

static int PinnedCardCount(const std::vector<ModCard>& cards) {
    return !cards.empty() && IsBanditPack(cards.front()) ? 1 : 0;
}

static const char* ModrinthProjectType(ContentKind kind) {
    switch (kind) {
    case ContentKind::Modpack: return "modpack";
    case ContentKind::ResourcePack: return "resourcepack";
    case ContentKind::Shader: return "shader";
    case ContentKind::Mod: break;
    }
    return "mod";
}

// modrinth tags resource packs with the minecraft loader. shaders filter on iris, oculus reads the same packs
static std::string ModrinthLoaderFor(ContentKind kind, const std::string& targetLoaderId) {
    switch (kind) {
    case ContentKind::ResourcePack: return "minecraft";
    case ContentKind::Shader: return "iris";
    case ContentKind::Mod:
    case ContentKind::Modpack: break;
    }
    return targetLoaderId;
}

static std::wstring BuildModrinthSearchUrl(const char* index, int limit, int offset, const std::wstring& query, ContentKind kind, const std::string& gameVersion, const std::string& loaderId) {
    std::string facets = std::string("[[\"project_type:") + ModrinthProjectType(kind) + "\"]";
    if (!loaderId.empty()) facets += ",[\"categories:" + loaderId + "\"]";
    facets += ",[\"versions:" + gameVersion + "\"]";
    facets += ",[\"client_side:required\",\"client_side:optional\"]]";
    std::wstring url = L"https://api.modrinth.com/v2/search?limit=" +
        std::to_wstring(limit) +
        L"&offset=" + std::to_wstring(offset) +
        L"&index=" + a2w(index) +
        L"&facets=" + a2w(FormUrlEncode(facets).c_str());
    if (!query.empty()) {
        url += L"&query=" + a2w(FormUrlEncode(w2a(query)).c_str());
    }
    return url;
}

struct IconJob {
    std::wstring url;
    std::wstring path;
};

static std::mutex g_iconMutex;
static std::vector<IconJob> g_iconJobs;
static size_t g_iconCursor = 0;
static std::atomic<bool> g_iconWorkerRun{false};
static std::thread g_iconWorker;
static struct IconWorkerCleanup {
    ~IconWorkerCleanup() {
        g_iconWorkerRun.store(false);
        if (g_iconWorker.joinable()) g_iconWorker.join();
    }
} g_iconWorkerCleanup;

// icons stream in on a worker so the grid renders instantly and a large result
// set doesn't block the UI on sequential downloads
static void IconWorkerLoop() {
    while (g_iconWorkerRun.load()) {
        IconJob job;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(g_iconMutex);
            if (g_iconCursor < g_iconJobs.size()) {
                job = g_iconJobs[g_iconCursor++];
                have = true;
            }
        }
        if (!have) {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            continue;
        }
        if (GetFileAttributesW(job.path.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        DownloadUrlToFile(job.url, job.path, nullptr);
    }
}

static void StartIconWorker() {
    if (g_iconWorkerRun.load()) return;
    g_iconWorkerRun.store(true);
    g_iconWorker = std::thread(IconWorkerLoop);
}

static void StopIconWorker() {
    std::lock_guard<std::mutex> lk(g_iconMutex);
    g_iconJobs.clear();
    g_iconCursor = 0;
}

static void QueueModIcons(const std::vector<ModCard>& cards) {
    std::lock_guard<std::mutex> lk(g_iconMutex);
    g_iconJobs.clear();
    g_iconCursor = 0;
    for (const auto& c : cards) {
        if (!c.iconUrl.empty() && !c.iconPath.empty() &&
            GetFileAttributesW(c.iconPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            g_iconJobs.push_back({ c.iconUrl, c.iconPath });
        }
    }
}

static void QueueModIconsAppend(const std::vector<ModCard>& cards, size_t startIndex) {
    std::lock_guard<std::mutex> lk(g_iconMutex);
    for (size_t i = startIndex; i < cards.size(); ++i) {
        const auto& c = cards[i];
        if (!c.iconUrl.empty() && !c.iconPath.empty() &&
            GetFileAttributesW(c.iconPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            g_iconJobs.push_back({ c.iconUrl, c.iconPath });
        }
    }
}

static std::wstring ModMetaPath(const std::wstring& runtimeRoot, const std::wstring& fileName) {
    return runtimeRoot + L"\\mod-meta\\" + SafeFileName(fileName) + L".meta";
}


static void WriteModMeta(const std::wstring& runtimeRoot, const std::wstring& fileName, const ModCard& card) {
    const std::wstring path = ModMetaPath(runtimeRoot, fileName);
    EnsureDirectoryTree(GetParentDir(path));
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return;
    const std::string body =
        "title\t" + w2a(StripNewlines(card.title)) + "\n" +
        "desc\t" + w2a(StripNewlines(card.description)) + "\n" +
        "icon\t" + w2a(card.iconPath) + "\n";
    f.write(body.data(), static_cast<std::streamsize>(body.size()));
}

struct ProfileModInstallMeta {
    std::wstring projectId;
    std::wstring title;
    bool dependency = false;
    std::set<std::wstring> requiredBy;
};

static std::wstring ProfileModInstallMetaDirFromModsDir(const std::wstring& userModsDir) {
    return GetParentDir(userModsDir) + L"\\.bandit\\mod-installs";
}

static std::wstring ProfileModInstallMetaPathFromModsDir(const std::wstring& userModsDir, const std::wstring& fileName) {
    return ProfileModInstallMetaDirFromModsDir(userModsDir) + L"\\" + SafeFileName(fileName) + L".meta";
}

static std::set<std::wstring> SplitCommaSet(const std::wstring& value) {
    std::set<std::wstring> out;
    size_t start = 0;
    while (start <= value.size()) {
        const size_t comma = value.find(L',', start);
        std::wstring part = value.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
        if (!part.empty()) out.insert(part);
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    return out;
}

static std::wstring JoinCommaSet(const std::set<std::wstring>& values) {
    std::wstring out;
    for (const std::wstring& value : values) {
        if (!out.empty()) out += L",";
        out += value;
    }
    return out;
}

static bool ReadProfileModInstallMetaFromModsDir(
    const std::wstring& userModsDir,
    const std::wstring& fileName,
    ProfileModInstallMeta& meta) {
    std::wstring body;
    if (!ReadTextFile(ProfileModInstallMetaPathFromModsDir(userModsDir, fileName), body)) return false;

    meta = {};
    std::wstringstream ss(body);
    std::wstring line;
    bool any = false;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const size_t tab = line.find(L'\t');
        if (tab == std::wstring::npos) continue;
        const std::wstring key = line.substr(0, tab);
        const std::wstring value = line.substr(tab + 1);
        if (key == L"projectId") { meta.projectId = value; any = true; }
        else if (key == L"title") { meta.title = value; any = true; }
        else if (key == L"dependency") { meta.dependency = value == L"1"; any = true; }
        else if (key == L"requiredBy") { meta.requiredBy = SplitCommaSet(value); any = true; }
    }
    return any;
}

static void WriteProfileModInstallMetaFromModsDir(
    const std::wstring& userModsDir,
    const std::wstring& fileName,
    const ProfileModInstallMeta& meta) {
    const std::wstring body =
        L"projectId\t" + StripNewlines(meta.projectId) + L"\n" +
        L"title\t" + StripNewlines(meta.title) + L"\n" +
        L"dependency\t" + std::wstring(meta.dependency ? L"1" : L"0") + L"\n" +
        L"requiredBy\t" + JoinCommaSet(meta.requiredBy) + L"\n";
    WriteTextFile(ProfileModInstallMetaPathFromModsDir(userModsDir, fileName), body);
}

static void RecordProfileModInstall(
    const std::wstring& userModsDir,
    const std::wstring& fileName,
    const std::wstring& projectId,
    const std::wstring& title,
    bool dependency,
    const std::wstring& requiredBy) {
    ProfileModInstallMeta meta;
    ReadProfileModInstallMetaFromModsDir(userModsDir, fileName, meta);
    const bool hadExistingMeta = !meta.projectId.empty() || !meta.title.empty() || meta.dependency || !meta.requiredBy.empty();
    if (!projectId.empty()) meta.projectId = projectId;
    if (!title.empty()) meta.title = title;
    if (!dependency) {
        meta.dependency = false;
        meta.requiredBy.clear();
    } else if (meta.dependency) {
        if (!requiredBy.empty()) meta.requiredBy.insert(requiredBy);
    } else if (!hadExistingMeta) {
        meta.dependency = true;
        if (!requiredBy.empty()) meta.requiredBy.insert(requiredBy);
    }
    if (meta.projectId.empty()) meta.projectId = projectId;
    WriteProfileModInstallMetaFromModsDir(userModsDir, fileName, meta);
}

static int RemoveProfileModAndUnusedDependencies(const std::wstring& runtimeRoot, const std::wstring& profileId, const std::wstring& jarName) {
    const std::wstring modsDir = ProfileModsDir(runtimeRoot, profileId);
    ProfileModInstallMeta removedMeta;
    const bool hasMeta = ReadProfileModInstallMetaFromModsDir(modsDir, jarName, removedMeta);

    int removed = 0;
    if (!DeleteFileW((modsDir + L"\\" + jarName).c_str()) &&
        !DeleteFileW((ProfileDisabledModsDir(runtimeRoot, profileId) + L"\\" + jarName).c_str())) return 0;
    ++removed;
    DeleteFileW(ModMetaPath(runtimeRoot, jarName).c_str());
    DeleteFileW(ProfileModInstallMetaPathFromModsDir(modsDir, jarName).c_str());

    if (!hasMeta || removedMeta.projectId.empty()) {
        return removed;
    }

    const std::vector<std::wstring> remaining = ListProfileMods(runtimeRoot, profileId);
    for (const std::wstring& candidate : remaining) {
        ProfileModInstallMeta meta;
        if (!ReadProfileModInstallMetaFromModsDir(modsDir, candidate, meta)) continue;
        if (!meta.dependency) continue;
        size_t erased = meta.requiredBy.erase(removedMeta.projectId);
        if (removedMeta.projectId.rfind(L"cf:", 0) == 0) erased += meta.requiredBy.erase(removedMeta.projectId.substr(3));
        if (erased == 0) continue;

        if (meta.requiredBy.empty()) {
            if (DeleteFileW((modsDir + L"\\" + candidate).c_str())) {
                ++removed;
                WriteLogF(L"Removed unused dependency mod: %s", candidate.c_str());
            } else { continue; }
            DeleteFileW(ModMetaPath(runtimeRoot, candidate).c_str());
            DeleteFileW(ProfileModInstallMetaPathFromModsDir(modsDir, candidate).c_str());
        } else {
            WriteProfileModInstallMetaFromModsDir(modsDir, candidate, meta);
        }
    }

    return removed;
}

// enabled and turned off jars in one name sorted list, so a toggled mod keeps its place in the grid
static void RefreshProfileModList(AuthUiState& state, const std::wstring& runtimeRoot) {
    std::vector<std::pair<std::wstring, bool>> all;
    for (const std::wstring& jar : ListProfileMods(runtimeRoot, state.modsProfileId)) all.emplace_back(jar, false);
    for (const std::wstring& jar : ListProfileDisabledMods(runtimeRoot, state.modsProfileId)) all.emplace_back(jar, true);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0; });
    state.modsProfileMods.clear();
    state.modsProfileModOff.clear();
    for (const auto& entry : all) {
        state.modsProfileMods.push_back(entry.first);
        state.modsProfileModOff.push_back(entry.second);
    }
    RebuildProfileShown(state);
}

static const int kModPageSize = 50;

// fabric api, curseforge project 306612
static const wchar_t* kCurseForgeFabricApiId = L"306612";

static bool FetchModrinthMods(const std::wstring& runtimeRoot, const char* index, const std::wstring& query, int offset, int limit, std::vector<ModCard>& out, int& totalHits, std::wstring& error, ContentKind kind, const std::string& gameVersion, const std::string& targetLoaderId) {
    using namespace winrt::Windows::Data::Json;
    error.clear();

    const std::string loaderId = ModrinthLoaderFor(kind, targetLoaderId);
    const std::wstring url = BuildModrinthSearchUrl(index, limit, offset, query, kind, gameVersion, loaderId);
    WriteLogF(L"Modrinth search url=%s", url.c_str());
    const HttpResult response = HttpGetString(url.c_str());
    if (!response.success()) {
        error = TrFormat(L"Modrinth search failed HTTP {0}", { std::to_wstring(response.status) });
        WriteLogF(L"%s", error.c_str());
        return false;
    }

    try {
        JsonObject root = JsonObject::Parse(winrt::to_hstring(response.body));
        if (!root.HasKey(L"hits") || root.GetNamedValue(L"hits").ValueType() != JsonValueType::Array) {
            error = Tr(L"Modrinth search returned no hits");
            return false;
        }
        totalHits = JsonIntOrZero(root, L"total_hits");

        JsonArray hits = root.GetNamedArray(L"hits");
        for (uint32_t i = 0; i < hits.Size(); ++i) {
            auto value = hits.GetAt(i);
            if (value.ValueType() != JsonValueType::Object) continue;
            JsonObject hit = value.GetObject();

            ModCard card;
            card.kind = kind;
            card.projectId = JsonStringOrEmpty(hit, L"project_id");
            card.slug = JsonStringOrEmpty(hit, L"slug");
            card.title = JsonStringOrEmpty(hit, L"title");
            card.description = JsonStringOrEmpty(hit, L"description");
            const std::wstring iconUrl = JsonStringOrEmpty(hit, L"icon_url");
            if (card.title.empty()) card.title = card.slug.empty() ? card.projectId : card.slug;
            if (card.description.empty()) {
                std::wstring what = Tr(ContentLabel(kind));
                if (kind == ContentKind::Mod || kind == ContentKind::Modpack) {
                    std::wstring loaderName = loaderId.empty() ? std::wstring(Tr(L"Vanilla")) : a2w(loaderId.c_str());
                    loaderName[0] = static_cast<wchar_t>(towupper(loaderName[0]));
                    what = TrFormat(L"{0} {1}", { loaderName, Tr(ContentNoun(kind, false)) });
                }
                card.description = TrFormat(L"{0} for Minecraft {1}", { what, a2w(gameVersion.c_str()) });
            }
            card.status = TrFormat(L"{0} downloads", { std::to_wstring(JsonIntOrZero(hit, L"downloads")) });
            if (!iconUrl.empty()) {
                card.iconUrl = iconUrl;
                card.iconPath = ModIconCachePath(runtimeRoot, card.projectId.empty() ? card.slug : card.projectId);
            }
            out.push_back(card);
        }
    } catch (const winrt::hresult_error& ex) {
        error = Tr(L"Could not parse Modrinth search response");
        WriteLogF(L"Modrinth search parse failed hr=0x%08X msg=%s",
            static_cast<unsigned int>(ex.code()), ex.message().c_str());
        return false;
    }

    return true;
}

static bool FetchTabPage(
    const AuthUiState& state,
    const std::wstring& runtimeRoot,
    int offset,
    std::vector<ModCard>& out,
    int& totalHits,
    std::wstring& error) {
    const ModsTabInfo& tab = ModsTabAt(state.selectedModsTab);
    const LaunchTarget target = CurrentModsTarget(state);
    const std::string gameVersion = w2a(target.minecraftVersion);
    const std::wstring& query = state.modsSearchQuery;

    if (state.modsSource != ModSource::CurseForge) {
        const char* index = !query.empty() ? "relevance" : (tab.sortByDownloads ? "downloads" : "newest");
        return FetchModrinthMods(runtimeRoot, index, query, offset, kModPageSize, out, totalHits,
            error, tab.kind, gameVersion, ModrinthLoaderId(target.loader));
    }

    // curseforge has no relevance sort, downloads is the closest
    const bool byDownloads = tab.sortByDownloads || !query.empty();
    const size_t before = out.size();
    if (!curseforge::Search(query, offset, kModPageSize, tab.kind, byDownloads, gameVersion,
            target.loader, out, totalHits, error)) {
        return false;
    }
    for (size_t i = before; i < out.size(); ++i) {
        if (out[i].iconUrl.empty()) continue;
        out[i].iconPath = ModIconCachePath(runtimeRoot,
            L"cf-" + (out[i].projectId.empty() ? out[i].slug : out[i].projectId));
    }
    return true;
}

static std::atomic<bool> g_installResultReady{false};
static std::atomic<bool> g_installResultOk{false};
static std::mutex g_installStatusMutex;
static std::wstring g_installStatus;

static void SetInstallStatus(const std::wstring& s) {
    std::lock_guard<std::mutex> lk(g_installStatusMutex);
    g_installStatus = s;
}

static std::wstring GetInstallStatus() {
    std::lock_guard<std::mutex> lk(g_installStatusMutex);
    return g_installStatus;
}

static std::wstring MbStr(unsigned long long bytes) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.1f", static_cast<double>(bytes) / 1048576.0);
    return buf;
}

static std::function<void(unsigned long long)> MakeInstallProgress(const std::wstring& label, unsigned long long total) {
    return [label, total](unsigned long long done) {
        std::wstring s = label;
        if (total > 0) s += L"  " + TrFormat(L"{0} / {1} MB", { MbStr((std::min)(done, total)), MbStr(total) });
        else s += L"  " + TrFormat(L"{0} MB", { MbStr(done) });
        SetInstallStatus(s);
    };
}

static bool ExtractPrimaryModrinthFile(
    const winrt::Windows::Data::Json::JsonObject& version,
    std::wstring& url,
    std::wstring& filename,
    std::string& sha1,
    unsigned long long& size) {
    using namespace winrt::Windows::Data::Json;
    size = 0;
    if (!version.HasKey(L"files") || version.GetNamedValue(L"files").ValueType() != JsonValueType::Array) {
        return false;
    }

    JsonArray files = version.GetNamedArray(L"files");
    JsonObject selected = nullptr;
    for (uint32_t i = 0; i < files.Size(); ++i) {
        auto value = files.GetAt(i);
        if (value.ValueType() != JsonValueType::Object) continue;
        JsonObject file = value.GetObject();
        if (!selected || JsonBoolOrFalse(file, L"primary")) {
            selected = file;
            if (JsonBoolOrFalse(file, L"primary")) break;
        }
    }
    if (!selected) return false;

    url = JsonStringOrEmpty(selected, L"url");
    filename = JsonStringOrEmpty(selected, L"filename");
    if (selected.HasKey(L"size") && selected.GetNamedValue(L"size").ValueType() == JsonValueType::Number) {
        size = static_cast<unsigned long long>(selected.GetNamedNumber(L"size"));
    }
    if (selected.HasKey(L"hashes") &&
        selected.GetNamedValue(L"hashes").ValueType() == JsonValueType::Object) {
        sha1 = w2a(JsonStringOrEmpty(selected.GetNamedObject(L"hashes"), L"sha1"));
    }
    return !url.empty() && !filename.empty();
}

struct BlockedMod {
    const wchar_t* token;
    const wchar_t* reason;
};

// Mods known to break this UWP runtime. Match on filename token boundaries so
// blocked mods do not also remove dependency libraries with similar names.
static const BlockedMod kBlockedMods[] = {
    { L"crashassistant", L"Crash Assistant starts an external helper and hangs before GLFW startup" },
    { L"crash-assistant", L"Crash Assistant starts an external helper and hangs before GLFW startup" },
    { L"crash_assistant", L"Crash Assistant starts an external helper and hangs before GLFW startup" },
	{ L"flashback", L"Xbox does not have win32, which Flashback requires to run." },
	{ L"ixeris", L"Ixeris replaces GLFW event polling/threading, which conflicts with the UWP GLFW shim" },
    { L"rrls", L"Remove Reloading Screen failed config file canonical-path checks under LocalState" },
    { L"remove-reloading-screen", L"Remove Reloading Screen failed config file canonical-path checks under LocalState" },
	{ L"vulkanmod", L"Xbox doesn't use Vulkan." },
	{ L"xaeros-minimap", L"Exception Access Violation" },
    { L"xaeros-world-map", L"Exception Access Violation" },
};

static bool IsAsciiNameChar(wchar_t ch) {
    return (ch >= L'a' && ch <= L'z') ||
           (ch >= L'0' && ch <= L'9');
}

static bool FilenameHasBlockedToken(const std::wstring& lower, const std::wstring& token) {
    size_t pos = lower.find(token);
    while (pos != std::wstring::npos) {
        const size_t end = pos + token.size();
        const bool leftOk = pos == 0 || !IsAsciiNameChar(lower[pos - 1]);
        const bool rightOk = end >= lower.size() || !IsAsciiNameChar(lower[end]);
        if (leftOk && rightOk) return true;
        pos = lower.find(token, pos + 1);
    }
    return false;
}

static const BlockedMod* FindBlockedModFile(const std::wstring& fileName) {
    const std::wstring lower = ToLowerW(fileName);
    for (const BlockedMod& b : kBlockedMods) {
        if (FilenameHasBlockedToken(lower, b.token)) return &b;
    }
    return nullptr;
}

bool IsBlockedModFileName(const std::wstring& fileName) {
    return FindBlockedModFile(fileName) != nullptr;
}

static std::vector<std::string> SplitConstraintAlternatives(const std::string& constraint) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t pos = constraint.find("||", start);
        std::string part = constraint.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
        while (!part.empty() && isspace(static_cast<unsigned char>(part.front()))) part.erase(part.begin());
        while (!part.empty() && isspace(static_cast<unsigned char>(part.back()))) part.pop_back();
        if (!part.empty()) out.push_back(part);
        if (pos == std::string::npos) break;
        start = pos + 2;
    }
    return out;
}

static int CompareFabricVersions(std::string left, std::string right) {
    left = left.substr(0, left.find('+'));
    right = right.substr(0, right.find('+'));
    const size_t ld = left.find('-'), rd = right.find('-');
    auto split = [](const std::string& text) {
        std::vector<std::string> parts;
        std::stringstream input(text);
        std::string part;
        while (std::getline(input, part, '.')) parts.push_back(part);
        return parts;
    };
    auto numeric = [](const std::string& value) { return !value.empty() && value.find_first_not_of("0123456789") == std::string::npos; };
    auto numberCompare = [](std::string a, std::string b) {
        a.erase(0, (std::min)(a.find_first_not_of('0'), a.size() - 1));
        b.erase(0, (std::min)(b.find_first_not_of('0'), b.size() - 1));
        if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
        return a == b ? 0 : (a < b ? -1 : 1);
    };
    const auto lc = split(left.substr(0, ld)), rc = split(right.substr(0, rd));
    for (size_t i = 0; i < (std::max)(lc.size(), rc.size()); ++i) {
        const int cmp = numberCompare(i < lc.size() ? lc[i] : "0", i < rc.size() ? rc[i] : "0");
        if (cmp != 0) return cmp;
    }
    if (ld == std::string::npos || rd == std::string::npos) {
        if (ld == rd) return 0;
        return ld == std::string::npos ? 1 : -1;
    }
    const auto lp = split(left.substr(ld + 1)), rp = split(right.substr(rd + 1));
    for (size_t i = 0; i < (std::min)(lp.size(), rp.size()); ++i) {
        if (lp[i] == rp[i]) continue;
        const bool ln = numeric(lp[i]), rn = numeric(rp[i]);
        if (ln != rn) return ln ? -1 : 1;
        return ln ? numberCompare(lp[i], rp[i]) : (lp[i] < rp[i] ? -1 : 1);
    }
    return lp.size() == rp.size() ? 0 : (lp.size() < rp.size() ? -1 : 1);
}

static bool SatisfiesVersionPredicatePart(const std::string& actual, std::string part) {
    if (part.empty() || part == "*") return true;
    std::string op = "=";
    size_t start = 0;
    if (part.rfind(">=", 0) == 0 || part.rfind("<=", 0) == 0 || part.rfind("==", 0) == 0) { op = part.substr(0, 2); start = 2; }
    else if (std::string("><=~^").find(part[0]) != std::string::npos) { op = part.substr(0, 1); start = 1; }
    std::string expected = part.substr(start);
    const size_t wildcard = expected.substr(0, expected.find_first_of("-+")).find_first_of("xX*");
    if (wildcard != std::string::npos) {
        if (wildcard == 0) return expected.size() == 1;
        if (expected[wildcard - 1] != '.' || expected.find('-') != std::string::npos) return actual == expected;
        const auto prefix = expected.substr(0, wildcard - 1);
        if (expected.substr(wildcard).find_first_not_of("xX*") != std::string::npos) return actual == expected;
        op = std::count(prefix.begin(), prefix.end(), '.') == 0 ? "^" : "~";
        expected = prefix + "-";
    }
    static const std::regex semantic("[0-9]+(\\.[0-9]+)*(-[0-9A-Za-z.-]*)?(\\+[0-9A-Za-z.-]+)?");
    if (!std::regex_match(actual, semantic) || !std::regex_match(expected, semantic)) {
        if (op == ">" || op == "<" || expected.empty()) { WriteLog(L"Fabric range not recognized. Loader will validate it"); return true; }
        return actual == expected;
    }
    const int cmp = CompareFabricVersions(actual, expected);
    if (op == ">=") return cmp >= 0;
    if (op == "<=") return cmp <= 0;
    if (op == ">") return cmp > 0;
    if (op == "<") return cmp < 0;
    if (op == "^" || op == "~") {
        const std::string base = expected.substr(0, expected.find_first_of("-+"));
        const size_t first = base.find('.');
        const size_t boundary = op == "^" || first == std::string::npos ? first : base.find('.', first + 1);
        const std::string prefix = base.substr(0, boundary);
        const auto suffixStart = prefix.find_last_of('.');
        std::string next = prefix.substr(suffixStart == std::string::npos ? 0 : suffixStart + 1);
        size_t i = next.size();
        while (i > 0 && next[i - 1] == '9') { next[--i] = '0'; }
        if (i == 0) next.insert(next.begin(), '1'); else ++next[i - 1];
        const std::string upper = (suffixStart == std::string::npos ? std::string() : prefix.substr(0, suffixStart + 1)) + next + "-";
        return cmp >= 0 && CompareFabricVersions(actual, upper) < 0;
    }
    return cmp == 0;
}

static bool SatisfiesVersionPredicate(const std::string& actual, const std::wstring& predicate) {
    std::string constraint = w2a(predicate);
    while (!constraint.empty() && isspace(static_cast<unsigned char>(constraint.front()))) constraint.erase(constraint.begin());
    while (!constraint.empty() && isspace(static_cast<unsigned char>(constraint.back()))) constraint.pop_back();
    if (constraint.empty() || constraint == "*") return true;

    std::vector<std::string> alternatives = SplitConstraintAlternatives(constraint);
    if (alternatives.empty()) alternatives.push_back(constraint);
    for (const std::string& alternative : alternatives) {
        std::stringstream ss(alternative);
        std::string part;
        bool ok = true;
        bool sawPart = false;
        while (ss >> part) {
            sawPart = true;
            if (!SatisfiesVersionPredicatePart(actual, part)) {
                ok = false;
                break;
            }
        }
        if (ok && sawPart) return true;
    }
    return false;
}

static bool ModJarMatchesFabricLoader(const std::wstring& jarPath, const std::string& loaderVersion, std::wstring& reason) {
    using namespace winrt::Windows::Data::Json;
    reason.clear();
    if (loaderVersion.empty()) return true;

    std::wstring fabricModJson;
    if (!ReadZipTextFile(jarPath, "fabric.mod.json", fabricModJson)) {
        return true;
    }

    try {
        JsonObject root = JsonObject::Parse(winrt::hstring(fabricModJson.c_str()));
        if (!root.HasKey(L"depends") || root.GetNamedValue(L"depends").ValueType() != JsonValueType::Object) {
            return true;
        }
        JsonObject depends = root.GetNamedObject(L"depends");
        if (!depends.HasKey(L"fabricloader")) return true;

        const IJsonValue value = depends.GetNamedValue(L"fabricloader");
        std::vector<std::wstring> predicates;
        if (value.ValueType() == JsonValueType::String) {
            predicates.push_back(depends.GetNamedString(L"fabricloader").c_str());
        } else if (value.ValueType() == JsonValueType::Array) {
            JsonArray arr = value.GetArray();
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                if (arr.GetAt(i).ValueType() == JsonValueType::String) {
                    predicates.push_back(arr.GetAt(i).GetString().c_str());
                }
            }
        }

        if (predicates.empty()) return true;
        for (const std::wstring& predicate : predicates) {
            if (SatisfiesVersionPredicate(loaderVersion, predicate)) return true;
        }

        reason = TrFormat(L"requires Fabric Loader {0}, target has {1}", { predicates.front(), a2w(loaderVersion.c_str()) });
        return false;
    } catch (...) {
        return true;
    }
}

static bool FabricModDependsOn(const std::wstring& jarPath, const wchar_t* modId) {
    using namespace winrt::Windows::Data::Json;
    if (!modId || !*modId) return false;

    std::wstring fabricModJson;
    if (!ReadZipTextFile(jarPath, "fabric.mod.json", fabricModJson)) {
        return false;
    }

    try {
        JsonObject root = JsonObject::Parse(winrt::hstring(fabricModJson.c_str()));
        if (!root.HasKey(L"depends") || root.GetNamedValue(L"depends").ValueType() != JsonValueType::Object) {
            return false;
        }

        JsonObject depends = root.GetNamedObject(L"depends");
        return depends.HasKey(modId);
    } catch (...) {
        return false;
    }
}

int PurgeBlockedModsFromDir(const std::wstring& runtimeRoot, const std::wstring& modsDir) {
    int removed = 0;
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((modsDir + L"\\*.jar").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const BlockedMod* blocked = FindBlockedModFile(fd.cFileName);
        if (!blocked) continue;
        const std::wstring path = modsDir + L"\\" + fd.cFileName;
        WriteLogF(L"Removing blocked mod before launch: %s (%s)", fd.cFileName, blocked->reason);
        if (DeleteFileW(path.c_str())) {
            DeleteFileW(ModMetaPath(runtimeRoot, fd.cFileName).c_str());
            ++removed;
        } else {
            WriteLogF(L"Failed to remove blocked mod: %s err=%u", path.c_str(), GetLastError());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return removed;
}

static bool InstallModrinthProjectRecursive(
    const std::wstring& projectIdOrSlug,
    const std::wstring& runtimeRoot,
    const std::wstring& userModsDir,
    std::set<std::wstring>& visited,
    std::vector<std::wstring>& installed,
    const ModCard* topMeta,
    std::wstring& error,
    const std::string& gameVersion,
    const std::string& loaderId,
    const std::string& loaderVersion,
    const std::wstring& rootProjectId,
    bool installingDependency,
    const std::wstring& pinnedVersion = L"") {
    using namespace winrt::Windows::Data::Json;
    if (projectIdOrSlug.empty()) {
        error = Tr(L"Missing Modrinth project id");
        return false;
    }
    const std::wstring visitId = pinnedVersion.empty() ? projectIdOrSlug : L"version:" + pinnedVersion;
    if (visited.find(visitId) != visited.end()) {
        return true;
    }
    visited.insert(visitId);

    const std::string project = w2a(projectIdOrSlug);
    const std::string versions = FormUrlEncode("[\"" + gameVersion + "\"]");
    const std::wstring url = !pinnedVersion.empty()
        ? L"https://api.modrinth.com/v2/version/" + a2w(FormUrlEncode(w2a(pinnedVersion)).c_str())
        : L"https://api.modrinth.com/v2/project/" + a2w(FormUrlEncode(project).c_str()) +
        L"/version?" +
        (loaderId.empty() ? std::wstring() : (L"loaders=" + a2w(FormUrlEncode("[\"" + loaderId + "\"]").c_str()) + L"&")) +
        L"game_versions=" + a2w(versions.c_str()) +
        L"&include_changelog=false";

    WriteLogF(L"Modrinth versions url=%s", url.c_str());
    const HttpResult response = HttpGetString(url.c_str());
    if (!response.success()) {
        error = TrFormat(L"Modrinth version lookup failed HTTP {0}", { std::to_wstring(response.status) });
        WriteLogF(L"%s project=%s", error.c_str(), projectIdOrSlug.c_str());
        return false;
    }

    try {
        JsonArray versionsArray;
        if (pinnedVersion.empty()) { versionsArray = JsonArray::Parse(winrt::to_hstring(response.body)); }
        else {
            JsonObject version = JsonObject::Parse(winrt::to_hstring(response.body));
            auto contains = [](const JsonArray& values, const std::string& expected) {
                for (uint32_t i = 0; i < values.Size(); ++i) if (w2a(values.GetAt(i).GetString().c_str()) == expected) return true;
                return false;
            };
            if (!contains(version.GetNamedArray(L"game_versions"), gameVersion) ||
                (!loaderId.empty() && !contains(version.GetNamedArray(L"loaders"), loaderId))) {
                error = Tr(L"Pinned dependency does not support the selected target"); return false;
            }
            versionsArray.Append(version);
        }
        if (versionsArray.Size() == 0) {
            error = TrFormat(L"No {0} {1} version was found", { loaderId.empty() ? std::wstring(Tr(L"compatible")) : a2w(loaderId.c_str()), a2w(gameVersion.c_str()) });
            return false;
        }

        std::vector<JsonObject> candidates;
        for (uint32_t i = 0; i < versionsArray.Size(); ++i) {
            auto value = versionsArray.GetAt(i);
            if (value.ValueType() != JsonValueType::Object) continue;
            JsonObject candidate = value.GetObject();
            if (JsonStringOrEmpty(candidate, L"version_type") == L"release") {
                candidates.push_back(candidate);
            }
        }
        for (uint32_t i = 0; i < versionsArray.Size(); ++i) {
            auto value = versionsArray.GetAt(i);
            if (value.ValueType() != JsonValueType::Object) continue;
            JsonObject candidate = value.GetObject();
            if (JsonStringOrEmpty(candidate, L"version_type") != L"release") {
                candidates.push_back(candidate);
            }
        }
        if (candidates.empty()) {
            error = Tr(L"No installable Modrinth version was found");
            return false;
        }

        EnsureDirectoryTree(userModsDir);
        std::wstring lastSkipReason;
        for (JsonObject version : candidates) {
            std::wstring downloadUrl;
            std::wstring filename;
            std::string sha1;
            unsigned long long fileSize = 0;
            if (!ExtractPrimaryModrinthFile(version, downloadUrl, filename, sha1, fileSize)) {
                lastSkipReason = Tr(L"version without downloadable file");
                continue;
            }
            if (sha1.empty()) {
                lastSkipReason = Tr(L"version without a sha1 hash");
                continue;
            }
            if (const BlockedMod* blocked = FindBlockedModFile(filename)) {
                error = TrFormat(L"Blocked incompatible mod: {0}", { filename });
                WriteLogF(L"%s (%s)", error.c_str(), blocked->reason);
                return false;
            }

            const std::wstring actualProjectId = JsonStringOrEmpty(version, L"project_id").empty()
                ? projectIdOrSlug
                : JsonStringOrEmpty(version, L"project_id");
            const auto flag = compat::Lookup(topMeta ? topMeta->slug : projectIdOrSlug, actualProjectId,
                a2w(gameVersion.c_str()), a2w(loaderId.c_str()), JsonStringOrEmpty(version, L"version_number"));
            if (flag.found && flag.severity == L"block") {
                lastSkipReason = flag.severity + L" " + flag.note;
                continue;
            }
            const std::wstring destination = userModsDir + L"\\" + SafeFileName(filename);
            const std::wstring installedFileName = SafeFileName(filename);

            const std::wstring tempPath = destination + L".download";
            DeleteFileW(tempPath.c_str());
            WriteLogF(L"Downloading Modrinth mod candidate %s", filename.c_str());
            SetInstallStatus(TrFormat(L"Checking {0}", { filename }));
            if (!DownloadUrlToFile(downloadUrl, tempPath, MakeInstallProgress(TrFormat(L"Checking {0}", { filename }), fileSize))) {
                DeleteFileW(tempPath.c_str());
                error = TrFormat(L"Mod download failed: {0}", { filename });
                return false;
            }

            if (!FileMatchesSha1(tempPath, sha1)) {
                DeleteFileW(tempPath.c_str());
                error = TrFormat(L"Mod verification failed: {0}", { filename });
                return false;
            }

            std::wstring incompatReason;
            if (!ModJarMatchesFabricLoader(tempPath, loaderVersion, incompatReason)) {
                DeleteFileW(tempPath.c_str());
                lastSkipReason = filename + L" " + incompatReason;
                WriteLogF(L"Skipping Modrinth file for target loader %s: %s",
                    a2w(loaderVersion.c_str()).c_str(), lastSkipReason.c_str());
                continue;
            }

            if (loaderId == "fabric" &&
                ToLowerW(projectIdOrSlug) != L"p7dr8msh" &&
                FabricModDependsOn(tempPath, L"fabric")) {
                WriteLogF(L"Mod %s requires Fabric API; ensuring Fabric API dependency", filename.c_str());
                if (!InstallModrinthProjectRecursive(L"P7dR8mSH", runtimeRoot, userModsDir, visited, installed, nullptr, error, gameVersion, loaderId, loaderVersion, rootProjectId, true)) {
                    DeleteFileW(tempPath.c_str());
                    return false;
                }
            }

            if (version.HasKey(L"dependencies") &&
                version.GetNamedValue(L"dependencies").ValueType() == JsonValueType::Array) {
                JsonArray dependencies = version.GetNamedArray(L"dependencies");
                for (uint32_t i = 0; i < dependencies.Size(); ++i) {
                    auto depValue = dependencies.GetAt(i);
                    if (depValue.ValueType() != JsonValueType::Object) continue;
                    JsonObject dep = depValue.GetObject();
                    if (JsonStringOrEmpty(dep, L"dependency_type") != L"required") continue;
                    const std::wstring depVersion = JsonStringOrEmpty(dep, L"version_id");
                    const std::wstring depProject = JsonStringOrEmpty(dep, L"project_id").empty() ? depVersion : JsonStringOrEmpty(dep, L"project_id");
                    if (!depProject.empty() &&
                        !InstallModrinthProjectRecursive(depProject, runtimeRoot, userModsDir, visited, installed, nullptr, error, gameVersion, loaderId, loaderVersion, rootProjectId, true, depVersion)) {
                        DeleteFileW(tempPath.c_str());
                        return false;
                    }
                }
            }

            if (!MoveFileExW(tempPath.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(tempPath.c_str());
                error = TrFormat(L"Could not install mod: {0}", { filename });
                WriteLogF(L"MoveFileEx failed for mod %s err=%u", destination.c_str(), GetLastError());
                return false;
            }

            installed.push_back(installedFileName);
            if (topMeta) {
                ModCard meta = *topMeta;
                WriteModMeta(runtimeRoot, installedFileName, meta);
            }
            RecordProfileModInstall(userModsDir, installedFileName, actualProjectId,
                topMeta ? topMeta->title : projectIdOrSlug,
                installingDependency, rootProjectId);
            if (flag.found) {
                if (!error.empty()) error += L"\n";
                error += flag.severity + L" " + filename + L" " + flag.note;
            }
            WriteLogF(L"Installed Modrinth mod %s", destination.c_str());
            return true;
        }

        error = TrFormat(L"No Modrinth file matched {0} / {1} {2}", { a2w(gameVersion.c_str()), a2w(loaderId.c_str()), a2w(loaderVersion.c_str()) });
        if (!lastSkipReason.empty()) error += L" (" + lastSkipReason + L")";
        return false;
    } catch (const winrt::hresult_error& ex) {
        error = Tr(L"Could not parse Modrinth version response");
        WriteLogF(L"Modrinth version parse failed hr=0x%08X msg=%s",
            static_cast<unsigned int>(ex.code()), ex.message().c_str());
        return false;
    }
}

static std::wstring CurseForgeProjectName(const std::wstring& modId) {
    long long id = 0;
    try {
        id = std::stoll(modId);
    } catch (...) {
        return modId;
    }
    std::vector<curseforge::ModInfo> infos;
    std::wstring error;
    if (!curseforge::ResolveModInfo({ id }, infos, error) || infos.empty() || infos.front().name.empty()) {
        return modId;
    }
    return infos.front().name;
}

static bool InstallCurseForgeProjectRecursive(
    const std::wstring& modId,
    const std::wstring& runtimeRoot,
    const std::wstring& userModsDir,
    std::set<std::wstring>& visited,
    std::vector<std::wstring>& installed,
    const ModCard* topMeta,
    std::wstring& error,
    const std::string& gameVersion,
    const std::wstring& loaderName,
    const std::string& loaderVersion,
    const std::wstring& rootProjectId,
    bool installingDependency) {
    if (modId.empty()) {
        error = Tr(L"Missing CurseForge project id");
        return false;
    }
    if (visited.find(modId) != visited.end()) return true;
    visited.insert(modId);

    // dependencies arrive as bare ids
    const std::wstring title = topMeta ? topMeta->title : CurseForgeProjectName(modId);

    curseforge::FileRef file;
    if (!curseforge::ResolveLatestFile(modId, gameVersion, loaderName, file, error)) {
        return false;
    }

    if (file.distributionBlocked) {
        error = TrFormat(L"{0} cannot be downloaded by third party launchers. Get it from curseforge.com and upload the jar in Remote Files.", { title });
        WriteLogF(L"CurseForge project %s has distribution disabled", modId.c_str());
        return false;
    }

    if (const BlockedMod* blocked = FindBlockedModFile(file.fileName)) {
        error = TrFormat(L"Blocked incompatible mod: {0}", { file.fileName });
        WriteLogF(L"%s (%s)", error.c_str(), blocked->reason);
        return false;
    }

    EnsureDirectoryTree(userModsDir);
    const std::wstring installedFileName = SafeFileName(file.fileName);
    const std::wstring destination = userModsDir + L"\\" + installedFileName;
    const std::wstring qualifiedId = modsource::QualifyProjectId(ModSource::CurseForge, modId);

    const std::wstring tempPath = destination + L".download";
    DeleteFileW(tempPath.c_str());
    WriteLogF(L"Downloading CurseForge file %s", file.fileName.c_str());
    SetInstallStatus(TrFormat(L"Checking {0}", { file.fileName }));
    if (!curseforge::DownloadFile(file, tempPath, MakeInstallProgress(TrFormat(L"Checking {0}", { file.fileName }), file.fileSize))) {
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Mod download failed: {0}", { file.fileName });
        return false;
    }

    if (!file.sha1.empty() && !FileMatchesSha1(tempPath, file.sha1)) {
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Mod verification failed: {0}", { file.fileName });
        return false;
    }

    std::wstring incompatReason;
    if (!ModJarMatchesFabricLoader(tempPath, loaderVersion, incompatReason)) {
        DeleteFileW(tempPath.c_str());
        error = file.fileName + L" " + incompatReason;
        WriteLogF(L"Skipping CurseForge file for target loader %s: %s",
            a2w(loaderVersion.c_str()).c_str(), error.c_str());
        return false;
    }

    // curseforge often leaves fabric api out of dependencies. newer mods name it fabric-api, older ones fabric
    if (ToLowerW(loaderName) == L"fabric" && modId != kCurseForgeFabricApiId &&
        (FabricModDependsOn(tempPath, L"fabric-api") || FabricModDependsOn(tempPath, L"fabric"))) {
        WriteLogF(L"Mod %s requires Fabric API; ensuring Fabric API dependency", file.fileName.c_str());
        if (!InstallCurseForgeProjectRecursive(kCurseForgeFabricApiId, runtimeRoot, userModsDir, visited,
                installed, nullptr, error, gameVersion, loaderName, loaderVersion, rootProjectId, true)) {
            DeleteFileW(tempPath.c_str());
            return false;
        }
    }

    for (const long long dependency : file.requiredDependencies) {
        if (!InstallCurseForgeProjectRecursive(std::to_wstring(dependency), runtimeRoot, userModsDir,
                visited, installed, nullptr, error, gameVersion, loaderName, loaderVersion, rootProjectId, true)) {
            DeleteFileW(tempPath.c_str());
            return false;
        }
    }

    if (!MoveFileExW(tempPath.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Could not install mod: {0}", { file.fileName });
        WriteLogF(L"MoveFileEx failed for mod %s err=%u", destination.c_str(), GetLastError());
        return false;
    }

    installed.push_back(installedFileName);
    if (topMeta) {
        ModCard meta = *topMeta;
        WriteModMeta(runtimeRoot, installedFileName, meta);
    }
    RecordProfileModInstall(userModsDir, installedFileName, qualifiedId,
        title, installingDependency, rootProjectId);
    WriteLogF(L"Installed CurseForge mod %s", destination.c_str());
    return true;
}

static bool InstallModrinthProject(
    const ModCard& card,
    const std::wstring& runtimeRoot,
    const std::wstring& userModsDir,
    std::vector<std::wstring>& installed,
    std::wstring& error,
    const std::string& gameVersion,
    const std::string& loaderId,
    const std::string& loaderVersion) {
    std::set<std::wstring> visited;
    const std::wstring id = !card.projectId.empty() ? card.projectId : card.slug;
    return InstallModrinthProjectRecursive(id, runtimeRoot, userModsDir, visited, installed, &card, error, gameVersion, loaderId, loaderVersion, id, false);
}

static bool InstallModProject(
    const ModCard& card,
    const std::wstring& runtimeRoot,
    const std::wstring& userModsDir,
    std::vector<std::wstring>& installed,
    std::wstring& error,
    const std::string& gameVersion,
    const std::string& loaderId,
    const std::wstring& loaderName,
    const std::string& loaderVersion) {
    if (card.source != ModSource::CurseForge) {
        return InstallModrinthProject(card, runtimeRoot, userModsDir, installed, error,
            gameVersion, loaderId, loaderVersion);
    }
    std::set<std::wstring> visited;
    const std::wstring id = !card.projectId.empty() ? card.projectId : card.slug;
    return InstallCurseForgeProjectRecursive(id, runtimeRoot, userModsDir, visited, installed,
        &card, error, gameVersion, loaderName, loaderVersion, modsource::QualifyProjectId(ModSource::CurseForge, id), false);
}


static bool ResolveModrinthProjectFile(const std::wstring& idOrSlug, const wchar_t* noun, std::wstring& url, std::wstring& filename, std::string& sha1, unsigned long long& size, std::wstring& error, const std::string& gameVersion, const std::string& loaderId) {
    using namespace winrt::Windows::Data::Json;
    const std::string project = w2a(idOrSlug);
    const std::string versions = FormUrlEncode("[\"" + gameVersion + "\"]");
    const std::wstring vurl =
        L"https://api.modrinth.com/v2/project/" + a2w(FormUrlEncode(project).c_str()) +
        L"/version?" +
        (loaderId.empty() ? std::wstring() : (L"loaders=" + a2w(FormUrlEncode("[\"" + loaderId + "\"]").c_str()) + L"&")) +
        L"game_versions=" + a2w(versions.c_str()) +
        L"&include_changelog=false";
    const HttpResult response = HttpGetString(vurl.c_str());
    if (!response.success()) {
        error = TrFormat(L"Version lookup for this {0} failed HTTP {1}", { noun, std::to_wstring(response.status) });
        return false;
    }
    try {
        JsonArray arr = JsonArray::Parse(winrt::to_hstring(response.body));
        if (arr.Size() == 0) {
            error = TrFormat(L"No {0} build of this {1}", { a2w(gameVersion.c_str()), noun });
            return false;
        }
        JsonObject version = nullptr;
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            auto v = arr.GetAt(i);
            if (v.ValueType() != JsonValueType::Object) continue;
            JsonObject c = v.GetObject();
            if (JsonStringOrEmpty(c, L"version_type") == L"release") { version = c; break; }
            if (!version) version = c;
        }
        if (!version) { error = TrFormat(L"No installable {0} version found", { noun }); return false; }
        if (!ExtractPrimaryModrinthFile(version, url, filename, sha1, size)) {
            error = TrFormat(L"The {0} version had no downloadable file", { noun });
            return false;
        }
        return true;
    } catch (const winrt::hresult_error&) {
        error = TrFormat(L"Could not parse the {0} version response", { noun });
        return false;
    }
}

static bool InstallModpack(const ModCard& card, const std::wstring& runtimeRoot, const std::wstring& profileId, std::wstring& error, const std::string& gameVersion, const std::string& loaderId) {
    if (IsBanditPack(card)) {
        SetInstallStatus(TrFormat(L"Installing {0}...", { card.title }));
        std::wstring skippedNote;
        const bool ok = InstallModpackFromFile(BanditPackPath(), runtimeRoot, profileId, error, &skippedNote, MakeInstallProgress);
        if (ok && !skippedNote.empty()) error = skippedNote;
        return ok;
    }

    const std::wstring idOrSlug = !card.projectId.empty() ? card.projectId : card.slug;

    SetInstallStatus(TrFormat(L"Resolving {0}...", { card.title }));
    std::wstring mrUrl, mrName;
    std::string mrSha1;
    unsigned long long mrSize = 0;
    bool fromCurseForge = false;
    curseforge::FileRef packFile;

    if (card.source == ModSource::CurseForge) {
        // pack files are not reliably tagged with a loader
        if (!curseforge::ResolveLatestFile(idOrSlug, gameVersion, L"", packFile, error)) return false;
        if (packFile.distributionBlocked) {
            error = TrFormat(L"{0} cannot be downloaded by third party launchers. Get it from curseforge.com and import the zip in Remote Files.", { card.title });
            return false;
        }
        fromCurseForge = true;
        mrUrl = packFile.downloadUrl;
        mrName = packFile.fileName;
        mrSha1 = packFile.sha1;
        mrSize = packFile.fileSize;
    } else if (!ResolveModrinthProjectFile(idOrSlug, L"modpack", mrUrl, mrName, mrSha1, mrSize, error, gameVersion, loaderId)) {
        return false;
    }

    const std::wstring cacheDir = runtimeRoot + L"\\.modpack-cache";
    EnsureDirectoryTree(cacheDir);
    const std::wstring mrPath = cacheDir + L"\\" + SafeFileName(mrName);
    DeleteFileW(mrPath.c_str());
    const auto progress = MakeInstallProgress(TrFormat(L"Downloading {0}", { card.title }), mrSize);
    const bool fetched = fromCurseForge
        ? curseforge::DownloadFile(packFile, mrPath, progress)
        : DownloadUrlToFile(mrUrl, mrPath, progress);
    if (!fetched) { error = Tr(L"Pack download failed"); return false; }
    if (!mrSha1.empty() && !FileMatchesSha1(mrPath, mrSha1)) {
        DeleteFileW(mrPath.c_str());
        error = Tr(L"Pack verification failed");
        return false;
    }

    SetInstallStatus(TrFormat(L"Installing {0}...", { card.title }));
    std::wstring skippedNote;
    const bool ok = InstallModpackFromFile(mrPath, runtimeRoot, profileId, error, &skippedNote, MakeInstallProgress);
    DeleteFileW(mrPath.c_str());
    if (ok && !skippedNote.empty()) error = skippedNote;
    return ok;
}

// a filename check, because install records only cover mods added through the browser
static bool ProfileHasShaderLoader(const std::wstring& modsDir) {
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((modsDir + L"\\*.jar").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        const std::wstring name = ToLowerW(fd.cFileName);
        if (name.find(L"iris") != std::wstring::npos || name.find(L"oculus") != std::wstring::npos) {
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static bool InstallContentPack(
    const ModCard& card,
    const std::wstring& runtimeRoot,
    const std::wstring& profileId,
    const std::string& gameVersion,
    bool& alreadyInstalled,
    std::wstring& error) {
    alreadyInstalled = false;
    const std::wstring idOrSlug = !card.projectId.empty() ? card.projectId : card.slug;
    const wchar_t* noun = Tr(ContentNoun(card.kind, false));
    SetInstallStatus(TrFormat(L"Resolving {0}...", { card.title }));

    std::wstring url;
    std::wstring fileName;
    std::string sha1;
    unsigned long long size = 0;
    curseforge::FileRef cfFile;
    const bool fromCurseForge = card.source == ModSource::CurseForge;
    if (fromCurseForge) {
        if (!curseforge::ResolveLatestFile(idOrSlug, gameVersion, L"", cfFile, error)) return false;
        if (cfFile.distributionBlocked) {
            error = TrFormat(L"{0} cannot be downloaded by third party launchers. Get it from curseforge.com and put it in {1} with Remote Files.", { card.title, ContentFolder(card.kind) });
            return false;
        }
        fileName = cfFile.fileName;
        sha1 = cfFile.sha1;
        size = cfFile.fileSize;
    } else if (!ResolveModrinthProjectFile(idOrSlug, noun, url, fileName, sha1, size, error, gameVersion,
            ModrinthLoaderFor(card.kind, std::string()))) {
        return false;
    }

    const std::wstring folder = ProfileGameDir(runtimeRoot, profileId) + L"\\" + ContentFolder(card.kind);
    EnsureDirectoryTree(folder);
    const std::wstring destination = folder + L"\\" + SafeFileName(fileName);
    if (!sha1.empty() && FileMatchesSha1(destination, sha1)) {
        alreadyInstalled = true;
        return true;
    }

    const std::wstring tempPath = destination + L".download";
    DeleteFileW(tempPath.c_str());
    const auto progress = MakeInstallProgress(TrFormat(L"Downloading {0}", { card.title }), size);
    const bool fetched = fromCurseForge
        ? curseforge::DownloadFile(cfFile, tempPath, progress)
        : DownloadUrlToFile(url, tempPath, progress);
    if (!fetched) {
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Download failed: {0}", { fileName });
        return false;
    }
    if (!sha1.empty() && !FileMatchesSha1(tempPath, sha1)) {
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Verification failed: {0}", { fileName });
        return false;
    }
    if (!MoveFileExW(tempPath.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        WriteLogF(L"MoveFileEx failed for %s %s err=%u", noun, destination.c_str(), GetLastError());
        DeleteFileW(tempPath.c_str());
        error = TrFormat(L"Could not save {0}", { fileName });
        return false;
    }
    WriteLogF(L"Installed %s %s", noun, destination.c_str());
    return true;
}

static void CleanInlineMd(const std::wstring& s, std::wstring& out,
                          std::vector<std::pair<UINT32, UINT32>>& bold,
                          bool& boldOpen, UINT32& boldStart) {
    const size_t npos = std::wstring::npos;
    size_t i = 0;
    while (i < s.size()) {
        const wchar_t c = s[i];
        if (c == L'<') { const size_t e = s.find(L'>', i); if (e == npos) break; i = e + 1; continue; }
        if (c == L'!' && i + 1 < s.size() && s[i + 1] == L'[') {
            const size_t rb = s.find(L']', i + 2);
            if (rb != npos) {
                size_t j = rb + 1;
                if (j < s.size() && s[j] == L'(') { const size_t rp = s.find(L')', j); if (rp != npos) j = rp + 1; }
                i = j; continue;
            }
        }
        if (c == L'[') {
            const size_t rb = s.find(L']', i + 1);
            if (rb != npos) {
                size_t j = rb + 1; bool hasUrl = false; size_t rp = npos;
                if (j < s.size() && s[j] == L'(') { rp = s.find(L')', j); if (rp != npos) hasUrl = true; }
                CleanInlineMd(s.substr(i + 1, rb - (i + 1)), out, bold, boldOpen, boldStart);
                i = hasUrl ? rp + 1 : rb + 1; continue;
            }
        }
        if (c == L'`') { i++; continue; }
        if (c == L'~' && i + 1 < s.size() && s[i + 1] == L'~') { i += 2; continue; }
        if ((c == L'*' || c == L'_') && i + 1 < s.size() && s[i + 1] == c) {
            if (!boldOpen) { boldOpen = true; boldStart = static_cast<UINT32>(out.size()); }
            else { boldOpen = false; bold.push_back({ boldStart, static_cast<UINT32>(out.size()) - boldStart }); }
            i += 2; continue;
        }
        if (c == L'*' || c == L'_') { i++; continue; }
        out.push_back(c); i++;
    }
}

static std::wstring CleanMarkdown(const std::wstring& in,
                                  std::vector<std::pair<UINT32, UINT32>>& bold,
                                  std::vector<std::pair<UINT32, UINT32>>& head) {
    const size_t npos = std::wstring::npos;
    std::wstring src; src.reserve(in.size());
    for (wchar_t c : in) if (c != L'\r') src.push_back(c);

    std::wstring out;
    bool boldOpen = false; UINT32 boldStart = 0;
    int blankRun = 0;
    size_t pos = 0;
    while (true) {
        const size_t nl = src.find(L'\n', pos);
        std::wstring line = src.substr(pos, (nl == npos ? src.size() : nl) - pos);

        const size_t a = line.find_first_not_of(L" \t");
        std::wstring work = (a == npos) ? L"" : line.substr(a);

        bool isHr = false;
        if (work.size() >= 3) {
            const wchar_t h = work[0];
            if (h == L'-' || h == L'*' || h == L'_') {
                isHr = true;
                for (wchar_t ch : work) if (ch != h && ch != L' ') { isHr = false; break; }
            }
        }
        if (isHr) {
            out += L"\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\n";
            blankRun = 0;
            if (nl == npos) break; pos = nl + 1; continue;
        }

        bool heading = false;
        if (!work.empty() && work[0] == L'#') {
            size_t hc = 0; while (hc < work.size() && work[hc] == L'#') hc++;
            if (hc <= 6 && hc < work.size() && work[hc] == L' ') { heading = true; const size_t t = work.find_first_not_of(L" ", hc); work = (t == npos) ? L"" : work.substr(t); }
            else if (hc <= 6 && hc == work.size()) { work = L""; }
        }
        while (!work.empty() && work[0] == L'>') { work.erase(work.begin()); if (!work.empty() && work[0] == L' ') work.erase(work.begin()); }

        std::wstring prefix;
        if (work.size() >= 2 && (work[0] == L'-' || work[0] == L'*' || work[0] == L'+') && work[1] == L' ') { prefix = L"\u2022 "; work = work.substr(2); }

        if (work.empty() && prefix.empty()) {
            if (blankRun < 1) out += L"\n";
            blankRun++;
        } else {
            blankRun = 0;
            const UINT32 lineStart = static_cast<UINT32>(out.size());
            out += prefix;
            CleanInlineMd(work, out, bold, boldOpen, boldStart);
            if (heading) head.push_back({ lineStart, static_cast<UINT32>(out.size()) - lineStart });
            out += L"\n";
        }

        if (nl == npos) break;
        pos = nl + 1;
    }
    if (boldOpen) bold.push_back({ boldStart, static_cast<UINT32>(out.size()) - boldStart });
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    return out;
}

static void FetchProjectDetail(const std::wstring& idOrSlug, std::wstring& body, std::wstring& meta, std::vector<std::pair<UINT32, UINT32>>& bold, std::vector<std::pair<UINT32, UINT32>>& head) {
    using namespace winrt::Windows::Data::Json;
    const std::wstring url = L"https://api.modrinth.com/v2/project/" + a2w(FormUrlEncode(w2a(idOrSlug)).c_str());
    const HttpResult response = HttpGetString(url.c_str());
    if (!response.success()) { body = Tr(L"Could not load description."); return; }
    try {
        JsonObject root = JsonObject::Parse(winrt::to_hstring(response.body));
        std::wstring cats;
        if (root.HasKey(L"categories") && root.GetNamedValue(L"categories").ValueType() == JsonValueType::Array) {
            JsonArray a = root.GetNamedArray(L"categories");
            for (uint32_t i = 0; i < a.Size() && i < 6; ++i) {
                if (a.GetAt(i).ValueType() != JsonValueType::String) continue;
                if (!cats.empty()) cats += L", ";
                cats += a.GetAt(i).GetString().c_str();
            }
        }
        const int downloads = JsonIntOrZero(root, L"downloads");
        meta = cats;
        if (!meta.empty()) meta += L"  -  ";
        meta += TrFormat(L"{0} downloads", { std::to_wstring(downloads) });
        std::wstring raw = JsonStringOrEmpty(root, L"body");
        if (raw.empty()) raw = JsonStringOrEmpty(root, L"description");
        if (raw.size() > 6000) raw.resize(6000);
        body = CleanMarkdown(raw, bold, head);
        if (body.empty()) body = Tr(L"No description provided.");
    } catch (const winrt::hresult_error&) {
        body = Tr(L"Could not parse description.");
    }
}

static void LoadBanditPackDetail(std::wstring& body, std::wstring& meta, std::vector<std::pair<UINT32, UINT32>>& bold, std::vector<std::pair<UINT32, UINT32>>& head) {
    BanditPackInfo info;
    if (ReadBanditPackInfo(info)) {
        meta = TrFormat(L"Version {0}  -  Minecraft {1}  -  {2} mods",
            { info.version, TargetShortText(info.target), std::to_wstring(info.mods) });
    }
    std::wstring raw;
    if (ReadZipTextFile(BanditPackPath(), "about.md", raw)) body = CleanMarkdown(raw, bold, head);
    if (body.empty()) body = Tr(L"No description provided.");
}

static std::atomic<unsigned> g_detailReqId{0};
static std::mutex g_detailMutex;
static unsigned g_detailReadyId = 0;
static std::wstring g_detailBody;
static std::wstring g_detailMeta;
static std::vector<std::pair<UINT32, UINT32>> g_detailBold;
static std::vector<std::pair<UINT32, UINT32>> g_detailHead;
static unsigned StartDetailFetch(const ModCard& card) {
    const unsigned id = ++g_detailReqId;
    const std::wstring idOrSlug = !card.projectId.empty() ? card.projectId : card.slug;
    const ModSource source = card.source;
    const bool banditPack = IsBanditPack(card);
    std::thread([id, idOrSlug, source, banditPack]() {
        std::wstring body, meta;
        std::vector<std::pair<UINT32, UINT32>> bold, head;
        if (banditPack) {
            LoadBanditPackDetail(body, meta, bold, head);
        } else if (source == ModSource::CurseForge) {
            curseforge::FetchDetail(idOrSlug, body, meta, bold, head);
        } else {
            FetchProjectDetail(idOrSlug, body, meta, bold, head);
        }
        std::lock_guard<std::mutex> lk(g_detailMutex);
        if (id == g_detailReqId.load()) {
            g_detailBody = body;
            g_detailMeta = meta;
            g_detailBold = bold;
            g_detailHead = head;
            g_detailReadyId = id;
        }
    }).detach();
    return id;
}

static void ApplyCompatFlag(AuthUiState& state, const ModCard& card) {
    state.modsCompatWarn = false;
    state.modsCompatAcked = false;
    state.modsCompatNote.clear();
    if (card.kind != ContentKind::Mod) return;

    const LaunchTarget target = CurrentModsTarget(state);
    const compat::Flag flag = compat::Lookup(
        card.slug, card.projectId, target.minecraftVersion, target.loader);
    if (!flag.found) return;

    state.modsCompatWarn = true;
    state.modsCompatNote = flag.note.empty()
        ? (TrFormat(L"{0} is known to fail on this console.", { card.title }))
        : flag.note;
    if (!flag.severity.empty()) state.modsCompatNote = flag.severity + L": " + state.modsCompatNote;
}

static void StartInstallJob(const ModCard& card, const std::wstring& runtimeRoot, const LaunchTarget& target) {
    if (g_installRunning.load()) return;
    g_installRunning.store(true);
    g_installResultReady.store(false);
    SetInstallStatus(TrFormat(L"Starting {0}...", { card.title }));
    ModCard copy = card;
    std::wstring rootCopy = runtimeRoot;
    LaunchTarget targetCopy = target;
    std::thread([copy, rootCopy, targetCopy]() {
        const std::string gameVersion = w2a(targetCopy.minecraftVersion);
        const std::string loaderId = ModrinthLoaderId(targetCopy.loader);
        const std::string loaderVersion = w2a(targetCopy.loaderVersion);
        std::wstring err;
        bool ok = false;
        try {
            if (copy.kind == ContentKind::Modpack) {
                const std::wstring pid = CreateProfile(rootCopy, copy.title, targetCopy);
                if (pid.empty()) { SetInstallStatus(Tr(L"Could not save the new profile")); g_installResultOk.store(false); g_installRunning.store(false); g_installResultReady.store(true); return; }
                WriteLogF(L"Installing modpack '%s' target=%s into profile %s", copy.title.c_str(), targetCopy.targetId.c_str(), pid.c_str());
                ok = InstallModpack(copy, rootCopy, pid, err, gameVersion, loaderId);
                if (ok) {
                    const bool activeSaved = SetActiveProfileId(rootCopy, pid);
                    std::wstring installedNote = TrFormat(L"Installed profile {0}", { copy.title });
                    if (!activeSaved) installedNote += L". " + std::wstring(Tr(L"Could not save the active profile"));
                    if (!err.empty()) installedNote += L". " + err;
                    SetInstallStatus(installedNote);
                } else {
                    DeleteProfilePermanent(rootCopy, pid);
                    SetInstallStatus(err.empty() ? Tr(L"Modpack install failed") : err);
                }
            } else {
                const std::wstring active = GetActiveProfileId(rootCopy);
                if (active == kVanillaProfileId) {
                    ok = false;
                    SetInstallStatus(Tr(L"Vanilla is read-only. Pick or make a profile first."));
                } else {
                    const LaunchTarget activeTarget = ResolveProfileTarget(rootCopy, GetProfileById(rootCopy, active));
                    if (activeTarget.targetId != targetCopy.targetId) {
                        ok = false;
                        WriteLogF(L"Install blocked: browse target %s != active profile target %s",
                            targetCopy.targetId.c_str(), activeTarget.targetId.c_str());
                        SetInstallStatus(TrFormat(L"Active profile is {0}. Select or create a {1} profile to install these.", { TargetProfileText(activeTarget), TargetShortText(targetCopy) }));
                    } else if (copy.kind == ContentKind::Mod) {
                        std::vector<std::wstring> installed;
                        WriteLogF(L"Installing mod '%s' target=%s into profile %s", copy.title.c_str(), targetCopy.targetId.c_str(), active.c_str());
                        ok = InstallModProject(copy, rootCopy, ProfileModsDir(rootCopy, active), installed, err, gameVersion, loaderId, targetCopy.loader, loaderVersion);
                        SetInstallStatus(ok
                            ? ((installed.empty() ? std::wstring(Tr(L"Already installed")) : TrFormat(L"Installed {0} file(s)", { std::to_wstring(installed.size()) })) + (err.empty() ? std::wstring() : L"\n" + err))
                            : (err.empty() ? Tr(L"Install failed") : err));
                    } else {
                        bool alreadyInstalled = false;
                        WriteLogF(L"Installing %s '%s' target=%s into profile %s", ContentNoun(copy.kind, false),
                            copy.title.c_str(), targetCopy.targetId.c_str(), active.c_str());
                        ok = InstallContentPack(copy, rootCopy, active, gameVersion, alreadyInstalled, err);
                        if (!ok) {
                            SetInstallStatus(err.empty() ? Tr(L"Install failed") : err);
                        } else if (copy.kind == ContentKind::Shader && !ProfileHasShaderLoader(ProfileModsDir(rootCopy, active))) {
                            SetInstallStatus(TrFormat(L"Installed {0}. Shaders need Iris or Oculus in this profile, add one from Popular.", { copy.title }));
                        } else {
                            if (copy.kind == ContentKind::Shader) {
                                SetInstallStatus(alreadyInstalled
                                    ? TrFormat(L"Already installed {0}. Turn it on in game from Options, Video Settings, Shader Packs.", { copy.title })
                                    : TrFormat(L"Installed {0}. Turn it on in game from Options, Video Settings, Shader Packs.", { copy.title }));
                            } else {
                                SetInstallStatus(alreadyInstalled
                                    ? TrFormat(L"Already installed {0}. Turn it on in game from Options, Resource Packs.", { copy.title })
                                    : TrFormat(L"Installed {0}. Turn it on in game from Options, Resource Packs.", { copy.title }));
                            }
                        }
                    }
                }
            }
        } catch (const std::exception& ex) {
            WriteLogF(L"Install failed %s", a2w(ex.what()).c_str());
            SetInstallStatus(Tr(L"Install could not finish. Check available memory and storage"));
            ok = false;
        } catch (...) {
            SetInstallStatus(Tr(L"Install could not finish"));
            ok = false;
        }
        g_installResultOk.store(ok);
        g_installRunning.store(false);
        g_installResultReady.store(true);
    }).detach();
}

struct ProfileModUpdate {
    std::wstring jar;
    bool off = false;
    ProfileModInfo info;
};

static void StartProfileScan(AuthUiState& state, const std::wstring& runtimeRoot) {
    if (state.modsProfileId.empty() || state.modsProfileBuiltin) {
        state.modsProfileChecking = false;
        return;
    }
    const LaunchTarget target = ResolveProfileTarget(runtimeRoot, GetProfileById(runtimeRoot, state.modsProfileId));
    std::vector<std::string> loaders;
    const std::string loader = ModrinthLoaderId(target.loader);
    if (!loader.empty()) loaders.push_back(loader);
    if (loader == "quilt") loaders.push_back("fabric");
    state.modsProfileChecking = true;
    StartProfileModScan(runtimeRoot, state.modsProfileId, w2a(target.minecraftVersion), loaders);
}

static void KeepProfileSelectionVisible(AuthUiState& state) {
    const int rows = (std::max)(1, g_profileRowsVisible.load());
    const int selRow = state.modsProfileSel / 2;
    if (selRow < state.modsProfileScroll) state.modsProfileScroll = selRow;
    else if (selRow >= state.modsProfileScroll + rows) state.modsProfileScroll = selRow - rows + 1;
    if (state.modsProfileScroll < 0) state.modsProfileScroll = 0;
}

static void OpenProfile(AuthUiState& state, const std::wstring& runtimeRoot, const std::wstring& id, const std::wstring& name) {
    state.modsProfileOpen = true;
    state.modsProfileId = id;
    state.modsProfileName = name;
    state.modsProfileTargetText = ProfileDisplayTarget(runtimeRoot, id);
    state.modsProfileBuiltin = id == kVanillaProfileId;
    state.modsProfileControllerModEnabled = GetProfileById(runtimeRoot, id).controllerModEnabled;
    state.modsProfileInfo.clear();
    state.modsProfileQuery.clear();
    state.modsProfileSearchEditing = false;
    state.modsProfileScroll = 0;
    state.modsProfileFocus = profilefocus::kRail;
    state.modsProfileRailSel = 0;
    state.modsProfileSel = 0;
    RefreshProfileModList(state, runtimeRoot);
    StartProfileScan(state, runtimeRoot);
}

static bool UpdateProfileMod(
    const std::wstring& runtimeRoot,
    const std::wstring& profileId,
    const LaunchTarget& target,
    const ProfileModUpdate& update,
    const std::set<std::wstring>& profileProjects,
    std::wstring& error) {
    using namespace winrt::Windows::Data::Json;
    const std::wstring& title = update.info.name;
    const std::wstring url = L"https://api.modrinth.com/v2/version/" +
        a2w(FormUrlEncode(w2a(update.info.updateVersionId)).c_str());
    const HttpResult response = HttpGetString(url.c_str());
    JsonObject version{ nullptr };
    if (!response.success() || !JsonObject::TryParse(winrt::to_hstring(response.body), version)) {
        error = TrFormat(L"Could not look up the update for {0}", { title });
        return false;
    }

    std::wstring downloadUrl;
    std::wstring filename;
    std::string sha1;
    unsigned long long size = 0;
    if (!ExtractPrimaryModrinthFile(version, downloadUrl, filename, sha1, size) || sha1.empty()) {
        error = TrFormat(L"The {0} version had no downloadable file", { title });
        return false;
    }
    filename = SafeFileName(filename);
    if (FindBlockedModFile(filename)) {
        error = TrFormat(L"Blocked incompatible mod: {0}", { filename });
        return false;
    }

    const std::wstring modsDir = ProfileModsDir(runtimeRoot, profileId);
    const std::wstring liveDir = update.off ? ProfileDisabledModsDir(runtimeRoot, profileId) : modsDir;
    EnsureDirectoryTree(liveDir);
    const std::wstring temp = liveDir + L"\\" + filename + L".download";
    DeleteFileW(temp.c_str());
    if (!DownloadUrlToFile(downloadUrl, temp, MakeInstallProgress(TrFormat(L"Updating {0}", { title }), size))) {
        DeleteFileW(temp.c_str());
        error = TrFormat(L"Mod download failed: {0}", { filename });
        return false;
    }
    if (!FileMatchesSha1(temp, sha1)) {
        DeleteFileW(temp.c_str());
        error = TrFormat(L"Mod verification failed: {0}", { filename });
        return false;
    }
    std::wstring reason;
    if (!ModJarMatchesFabricLoader(temp, w2a(target.loaderVersion), reason)) {
        DeleteFileW(temp.c_str());
        error = filename + L" " + reason;
        return false;
    }

    if (version.HasKey(L"dependencies") && version.GetNamedValue(L"dependencies").ValueType() == JsonValueType::Array) {
        const JsonArray dependencies = version.GetNamedArray(L"dependencies");
        std::set<std::wstring> visited;
        std::vector<std::wstring> installed;
        for (uint32_t i = 0; i < dependencies.Size(); ++i) {
            if (dependencies.GetAt(i).ValueType() != JsonValueType::Object) continue;
            const JsonObject dep = dependencies.GetAt(i).GetObject();
            if (JsonStringOrEmpty(dep, L"dependency_type") != L"required") continue;
            const std::wstring depProject = JsonStringOrEmpty(dep, L"project_id");
            if (depProject.empty() || profileProjects.count(depProject)) continue;
            WriteLogF(L"Update of %s needs %s, installing it", title.c_str(), depProject.c_str());
            if (!InstallModrinthProjectRecursive(depProject, runtimeRoot, modsDir, visited, installed, nullptr, error,
                    w2a(target.minecraftVersion), ModrinthLoaderId(target.loader), w2a(target.loaderVersion),
                    update.info.projectId, true)) {
                DeleteFileW(temp.c_str());
                return false;
            }
        }
    }

    const std::wstring destination = liveDir + L"\\" + filename;
    if (!MoveFileExW(temp.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        error = TrFormat(L"Could not install mod: {0}", { filename });
        return false;
    }
    if (_wcsicmp(filename.c_str(), update.jar.c_str()) != 0) {
        DeleteFileW((liveDir + L"\\" + update.jar).c_str());
        ProfileModInstallMeta meta;
        if (ReadProfileModInstallMetaFromModsDir(modsDir, update.jar, meta)) {
            WriteProfileModInstallMetaFromModsDir(modsDir, filename, meta);
            DeleteFileW(ProfileModInstallMetaPathFromModsDir(modsDir, update.jar).c_str());
        } else {
            RecordProfileModInstall(modsDir, filename, update.info.projectId, title, false, L"");
        }
        ModCard card;
        card.projectId = update.info.projectId;
        card.title = title;
        card.description = update.info.description;
        card.iconPath = update.info.iconPath;
        WriteModMeta(runtimeRoot, filename, card);
    }
    WriteLogF(L"Updated %s from %s to %s", title.c_str(), update.jar.c_str(), filename.c_str());
    return true;
}

static void StartProfileUpdateJob(const AuthUiState& state, const std::wstring& runtimeRoot, const std::vector<ProfileModUpdate>& updates) {
    if (g_installRunning.load() || updates.empty()) return;
    g_installRunning.store(true);
    g_installResultReady.store(false);
    SetInstallStatus(Tr(L"Updating mods..."));
    std::set<std::wstring> projects;
    for (const auto& entry : state.modsProfileInfo) {
        if (!entry.second.projectId.empty()) projects.insert(entry.second.projectId);
    }
    const std::wstring profileId = state.modsProfileId;
    const LaunchTarget target = ResolveProfileTarget(runtimeRoot, GetProfileById(runtimeRoot, profileId));
    std::thread([runtimeRoot, profileId, target, updates, projects]() {
        int done = 0;
        std::wstring firstError;
        try {
            for (const ProfileModUpdate& update : updates) {
                SetInstallStatus(TrFormat(L"Updating {0}", { update.info.name }));
                std::wstring error;
                if (UpdateProfileMod(runtimeRoot, profileId, target, update, projects, error)) {
                    ++done;
                } else {
                    WriteLogF(L"Update of %s failed: %s", update.info.name.c_str(), error.c_str());
                    if (firstError.empty()) firstError = error.empty() ? TrFormat(L"Could not update {0}", { update.info.name }) : error;
                }
            }
        } catch (...) {
            if (firstError.empty()) firstError = Tr(L"Install could not finish");
        }
        const int total = static_cast<int>(updates.size());
        std::wstring status;
        if (done == total) {
            status = total == 1 ? TrFormat(L"Updated {0}", { updates.front().info.name })
                                : TrFormat(L"Updated {0} mods", { std::to_wstring(done) });
        } else {
            status = TrFormat(L"Updated {0} of {1} mods", { std::to_wstring(done), std::to_wstring(total) }) + L". " + firstError;
        }
        SetInstallStatus(status);
        g_installResultOk.store(done == total);
        g_installRunning.store(false);
        g_installResultReady.store(true);
    }).detach();
}

static ProfileModUpdate MakeProfileModUpdate(const AuthUiState& state, size_t mod) {
    ProfileModUpdate update;
    update.jar = state.modsProfileMods[mod];
    update.off = ProfileModOff(state, mod);
    if (const ProfileModInfo* info = ProfileModInfoAt(state, mod)) update.info = *info;
    if (update.info.name.empty()) update.info.name = ProfileModTitle(state, mod);
    return update;
}

static bool LoadRecommendedSlugsForTarget(
    const LaunchTarget& target,
    std::vector<std::wstring>& slugs,
    std::wstring& error) {
    using namespace winrt::Windows::Data::Json;

    slugs.clear();
    const std::wstring path = GetExecutableDir() + L"\\runtime\\recommended-mods.json";
    std::wstring text;
    if (!ReadTextFile(path, text)) {
        error = Tr(L"Recommended mods file is missing");
        WriteLogF(L"Recommended mods file missing: %s", path.c_str());
        return false;
    }

    std::wstring loader = target.loader;
    std::transform(loader.begin(), loader.end(), loader.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });

    try {
        const JsonObject root = JsonObject::Parse(winrt::hstring(text));
        const winrt::hstring loaderKey(loader);
        const winrt::hstring versionKey(target.minecraftVersion);
        if (!root.HasKey(loaderKey) || root.GetNamedValue(loaderKey).ValueType() != JsonValueType::Object) {
            error = TrFormat(L"No recommendations configured for {0}", { target.loader });
            return false;
        }

        const JsonObject versions = root.GetNamedObject(loaderKey);
        if (!versions.HasKey(versionKey) || versions.GetNamedValue(versionKey).ValueType() != JsonValueType::Array) {
            error = TrFormat(L"No recommendations configured for {0} {1}", { target.minecraftVersion, target.loader });
            return false;
        }

        const JsonArray configured = versions.GetNamedArray(versionKey);
        for (uint32_t i = 0; i < configured.Size(); ++i) {
            const IJsonValue value = configured.GetAt(i);
            if (value.ValueType() != JsonValueType::String || value.GetString().empty()) {
                error = TrFormat(L"Invalid recommended mod entry for {0} {1}", { target.minecraftVersion, target.loader });
                return false;
            }
            slugs.emplace_back(value.GetString().c_str());
        }
        return true;
    } catch (...) {
        error = Tr(L"Could not parse recommended mods file");
        WriteLogF(L"Recommended mods file parse failed: %s", path.c_str());
        return false;
    }
}

static bool ModrinthProjectHasTargetVersion(const std::wstring& projectIdOrSlug, const std::string& gameVersion, const std::string& loaderId) {
    using namespace winrt::Windows::Data::Json;
    if (projectIdOrSlug.empty() || gameVersion.empty()) return false;

    const std::string versions = FormUrlEncode("[\"" + gameVersion + "\"]");
    const std::wstring url =
        L"https://api.modrinth.com/v2/project/" + a2w(FormUrlEncode(w2a(projectIdOrSlug)).c_str()) +
        L"/version?" +
        (loaderId.empty() ? std::wstring() : (L"loaders=" + a2w(FormUrlEncode("[\"" + loaderId + "\"]").c_str()) + L"&")) +
        L"game_versions=" + a2w(versions.c_str());

    const HttpResult response = HttpGetString(url.c_str());
    if (!response.success()) {
        WriteLogF(L"Recommended version check failed HTTP %d project=%s url=%s",
            response.status,
            projectIdOrSlug.c_str(),
            url.c_str());
        return false;
    }

    try {
        return JsonArray::Parse(winrt::to_hstring(response.body)).Size() > 0;
    } catch (...) {
        WriteLogF(L"Recommended version check parse failed project=%s", projectIdOrSlug.c_str());
        return false;
    }
}

static bool FetchRecommendedMods(const std::wstring& runtimeRoot, const LaunchTarget& target, std::vector<ModCard>& out, std::wstring& error) {
    using namespace winrt::Windows::Data::Json;
    error.clear();

    std::vector<std::wstring> recommendedSlugs;
    if (!LoadRecommendedSlugsForTarget(target, recommendedSlugs, error)) {
        return false;
    }
    if (recommendedSlugs.empty()) {
        return true;
    }

    std::string ids = "[";
    bool first = true;
    for (const std::wstring& slug : recommendedSlugs) {
        if (!first) ids += ",";
        first = false;
        ids += "\"" + w2a(slug) + "\"";
    }
    ids += "]";

    const std::wstring url = L"https://api.modrinth.com/v2/projects?ids=" + a2w(FormUrlEncode(ids).c_str());
    const HttpResult response = HttpGetString(url.c_str());
    if (!response.success()) {
        error = TrFormat(L"Recommended fetch failed HTTP {0}", { std::to_wstring(response.status) });
        return false;
    }

    std::map<std::wstring, ModCard> bySlug;
    try {
        JsonArray arr = JsonArray::Parse(winrt::to_hstring(response.body));
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            auto value = arr.GetAt(i);
            if (value.ValueType() != JsonValueType::Object) continue;
            JsonObject project = value.GetObject();

            ModCard card;
            card.projectId = JsonStringOrEmpty(project, L"id");
            card.slug = JsonStringOrEmpty(project, L"slug");
            card.title = JsonStringOrEmpty(project, L"title");
            card.description = JsonStringOrEmpty(project, L"description");
            const std::wstring iconUrl = JsonStringOrEmpty(project, L"icon_url");
            if (card.title.empty()) card.title = card.slug.empty() ? card.projectId : card.slug;
            card.status = TrFormat(L"{0} downloads", { std::to_wstring(JsonIntOrZero(project, L"downloads")) });
            if (!iconUrl.empty()) {
                card.iconUrl = iconUrl;
                card.iconPath = ModIconCachePath(runtimeRoot, card.projectId.empty() ? card.slug : card.projectId);
            }
            std::wstring key = card.slug;
            std::transform(key.begin(), key.end(), key.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            bySlug[key] = card;
        }
    } catch (...) {
        error = Tr(L"Could not parse recommended response");
        return false;
    }

    const std::string gameVersion = w2a(target.minecraftVersion);
    const std::string loaderId = ModrinthLoaderId(target.loader);
    std::vector<ModCard> candidates;
    for (const std::wstring& slug : recommendedSlugs) {
        std::wstring key = slug;
        std::transform(key.begin(), key.end(), key.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        auto it = bySlug.find(key);
        if (it == bySlug.end()) continue;

        candidates.push_back(it->second);
    }
    for (size_t start = 0; start < candidates.size(); start += 4) {
        std::vector<std::future<bool>> checks;
        const size_t end = (std::min)(start + 4, candidates.size());
        for (size_t i = start; i < end; ++i) {
            const std::wstring project = candidates[i].projectId.empty() ? candidates[i].slug : candidates[i].projectId;
            checks.push_back(std::async(std::launch::async, [project, gameVersion, loaderId]() {
                const HRESULT initialized = RoInitialize(RO_INIT_MULTITHREADED);
                bool matches = false;
                try { matches = ModrinthProjectHasTargetVersion(project, gameVersion, loaderId); }
                catch (...) { WriteLog(L"Recommended version check failed"); }
                if (SUCCEEDED(initialized)) RoUninitialize();
                return matches;
            }));
        }
        for (size_t i = start; i < end; ++i) {
            if (checks[i - start].get()) out.push_back(candidates[i]);
        }
    }
    return true;
}

static void ScrollModsTargetIntoView(AuthUiState& state) {
    const int total = static_cast<int>(state.modsTargets.size());
    const int visible = (std::min)(total, kModsTargetRowsVisible);
    if (total <= visible) {
        state.modsTargetScroll = 0;
        return;
    }
    int scroll = state.modsTargetScroll;
    if (state.modsTargetSel < scroll) scroll = state.modsTargetSel;
    if (state.modsTargetSel > scroll + visible - 1) scroll = state.modsTargetSel - visible + 1;
    if (scroll > total - visible) scroll = total - visible;
    if (scroll < 0) scroll = 0;
    state.modsTargetScroll = scroll;
}

static void EnsureModsTargetState(AuthUiState& state, const std::wstring& runtimeRoot) {
    if (state.modsTargets.empty()) {
        state.modsTargets = LoadVersionCatalog(runtimeRoot);
    }
    if (state.modsBrowseTargetId.empty()) {
        const Profile active = GetProfileById(runtimeRoot, GetActiveProfileId(runtimeRoot));
        state.modsBrowseTargetId = ResolveProfileTarget(runtimeRoot, active).targetId;
    }
    const int idx = ModsTargetIndex(state);
    if (idx < 0 || idx >= static_cast<int>(state.modsTargets.size())) {
        state.modsBrowseTargetId = state.modsTargets.empty() ? DefaultLaunchTarget().targetId : state.modsTargets.front().targetId;
    }
}

static void SetModsTargetFromProfile(AuthUiState& state, const std::wstring& runtimeRoot, const std::wstring& profileId) {
    EnsureModsTargetState(state, runtimeRoot);
    const Profile profile = GetProfileById(runtimeRoot, profileId);
    state.modsBrowseTargetId = ResolveProfileTarget(runtimeRoot, profile).targetId;
}

static void FetchModsTab(AuthUiState& state, const std::wstring& runtimeRoot) {
    state.modsCards.clear();
    state.selectedModIndex = 0;
    state.modsScrollRow = 0;
    state.modsTotalHits = 0;
    state.modsExhausted = true;
    state.isError = false;
    state.activeProfileId = GetActiveProfileId(runtimeRoot);
    state.activeProfileName = ProfileDisplayName(runtimeRoot, state.activeProfileId);
    EnsureModsTargetState(state, runtimeRoot);

    const std::wstring query = state.modsSearchQuery;

    if (state.selectedModsTab == modstab::kProfiles) {
        EnsureProfilesInitialized(runtimeRoot);
        const std::wstring active = GetActiveProfileId(runtimeRoot);
        const std::wstring deletedBackup = LatestProfileBackup(runtimeRoot, L"deleted");
        if (!deletedBackup.empty()) {
            ModCard undo;
            undo.projectId = L"__restore_deleted__";
            undo.title = Tr(L"Undo deleted profile");
            undo.description = TrFormat(L"{0} - restore the last deleted profile", { ProfileBackupDisplayName(deletedBackup) });
            undo.status = L"A restore";
            state.modsCards.push_back(undo);
        }
        const std::wstring manualBackup = LatestProfileBackup(runtimeRoot, L"manual");
        if (!manualBackup.empty()) {
            ModCard restore;
            restore.projectId = L"__restore_backup__";
            restore.title = Tr(L"Restore profile backup");
            restore.description = TrFormat(L"{0} - restore the latest manual backup", { ProfileBackupDisplayName(manualBackup) });
            restore.status = Tr(L"A restore copy");
            state.modsCards.push_back(restore);
        }
        {
            ModCard add;
            add.projectId = L"__new__";
            add.title = Tr(L"+ New profile");
            add.description = TrFormat(L"Create {0} profile", { TargetProfileText(CurrentModsTarget(state)) });
            state.modsCards.push_back(add);
        }
        for (const Profile& p : LoadProfiles(runtimeRoot)) {
            MigrateLegacyProfileModsForProfile(runtimeRoot, p.id);
            ModCard c;
            c.projectId = L"__profile__";
            c.filePath = p.id;
            c.title = p.name;
            const bool isActive = (p.id == active);
            c.installed = isActive;
            const std::wstring targetText = TargetProfileText(ResolveProfileTarget(runtimeRoot, p));
            if (p.builtin) {
                c.description = TrFormat(L"{0} - Pure vanilla, no mods", { targetText });
            } else {
                const int n = ProfileModCount(runtimeRoot, p.id);
                c.description = targetText + L" - " + std::to_wstring(n) + (n == 1 ? L" mod" : L" mods");
            }
            c.status = isActive ? Tr(L"\u25CF Playing this") : L"";
            state.modsCards.push_back(c);
        }
        state.status = Tr(L"A open or restore  -  X delete profile  -  installs go to the active profile");
        return;
    }

    if (state.selectedModsTab == modstab::kRecommended) {
        std::vector<ModCard> all;
        std::wstring error;
        const LaunchTarget modsTarget = CurrentModsTarget(state);
        if (!FetchRecommendedMods(runtimeRoot, modsTarget, all, error)) {
            state.status = error.empty() ? Tr(L"Could not load recommended") : error;
            state.isError = true;
            PinBanditPack(state.modsCards, query);
            return;
        }
        if (query.empty()) {
            state.modsCards = std::move(all);
        } else {
            std::wstring lowerNeedle = query;
            std::transform(lowerNeedle.begin(), lowerNeedle.end(), lowerNeedle.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            for (auto& card : all) {
                std::wstring hay = card.title + L" " + card.slug;
                std::transform(hay.begin(), hay.end(), hay.begin(),
                    [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                if (hay.find(lowerNeedle) != std::wstring::npos) {
                    state.modsCards.push_back(std::move(card));
                }
            }
        }
        QueueModIcons(state.modsCards);
        state.status = state.modsCards.empty()
            ? Tr(L"No recommended mods")
            : TrFormat(L"{0} recommended", { std::to_wstring(state.modsCards.size()) });
        PinBanditPack(state.modsCards, query);
        return;
    }

    const ModsTabInfo& tab = ModsTabAt(state.selectedModsTab);
    const bool pinPack = state.selectedModsTab == modstab::kModpacks;
    std::wstring error;
    int total = 0;
    if (!FetchTabPage(state, runtimeRoot, 0, state.modsCards, total, error)) {
        state.status = error.empty()
            ? (TrFormat(L"Could not load {0}", { modsource::DisplayName(state.modsSource) }))
            : error;
        state.isError = true;
        if (pinPack) PinBanditPack(state.modsCards, query);
        return;
    }

    state.modsTotalHits = total;
    state.modsExhausted = static_cast<int>(state.modsCards.size()) >= total;
    QueueModIcons(state.modsCards);
    state.status = state.modsCards.empty()
        ? TrFormat(L"No {0} found", { Tr(ContentNoun(tab.kind, true)) })
        : TrFormat(L"{0} of {1}", { std::to_wstring(state.modsCards.size()), std::to_wstring(total) });
    if (pinPack) PinBanditPack(state.modsCards, query);
}

static std::future<std::pair<unsigned long long, AuthUiState>> g_browseJob;
static std::optional<AuthUiState> g_browsePending;
static std::wstring g_browseRoot;
static unsigned long long g_browseGeneration = 0;
static bool g_browseAppend = false;

static void StartBrowseJob() {
    if (!g_browsePending || g_browseJob.valid()) return;
    AuthUiState request = std::move(*g_browsePending);
    g_browsePending.reset();
    const auto generation = g_browseGeneration;
    const auto root = g_browseRoot;
    const bool append = g_browseAppend;
    g_browseJob = std::async(std::launch::async, [request = std::move(request), generation, root, append]() mutable {
        const HRESULT initialized = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            if (append) {
                int total = request.modsTotalHits;
                std::wstring error;
                const int before = static_cast<int>(request.modsCards.size());
                const int pinned = PinnedCardCount(request.modsCards);
                if (!FetchTabPage(request, root, before - pinned, request.modsCards, total, error)) {
                    request.isError = true; request.status = error;
                } else {
                    const int fetched = static_cast<int>(request.modsCards.size()) - pinned;
                    request.modsTotalHits = total;
                    request.modsExhausted = fetched >= total;
                    request.status = TrFormat(L"{0} of {1}", { std::to_wstring(fetched), std::to_wstring(total) });
                    QueueModIconsAppend(request.modsCards, static_cast<size_t>(before));
                }
            } else { FetchModsTab(request, root); }
        } catch (...) { request.isError = true; request.status = Tr(L"Mod lookup failed"); }
        if (SUCCEEDED(initialized)) RoUninitialize();
        return std::make_pair(generation, std::move(request));
    });
}

static void PollBrowseJob(AuthUiState& state) {
    if (g_browseJob.valid() && g_browseJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = g_browseJob.get();
        if (result.first == g_browseGeneration) {
            state.modsCards = std::move(result.second.modsCards);
            state.modsTotalHits = result.second.modsTotalHits;
            state.modsExhausted = result.second.modsExhausted;
            state.isError = result.second.isError;
            state.status = std::move(result.second.status);
        }
    }
    StartBrowseJob();
}

static void RequestBrowseJob(AuthUiState& state, const std::wstring& root, bool append) {
    ++g_browseGeneration;
    g_browsePending = state;
    g_browseRoot = root;
    g_browseAppend = append;
    state.status = Tr(L"Loading mods");
    StartBrowseJob();
}

static void LoadModsTab(AuthUiState& state, const std::wstring& runtimeRoot) {
    if (state.selectedModsTab == modstab::kProfiles) {
        ++g_browseGeneration;
        g_browsePending.reset();
        FetchModsTab(state, runtimeRoot);
    } else {
        state.modsCards.clear();
        state.selectedModIndex = 0;
        state.modsScrollRow = 0;
        RequestBrowseJob(state, runtimeRoot, false);
    }
}

static winrt::Windows::UI::Core::CoreWindow g_modsCharWindow{nullptr};
static winrt::event_token g_modsCharToken{};
static bool g_modsCharRegistered = false;

static winrt::Windows::UI::Text::Core::CoreTextEditContext g_editContext{nullptr};
static winrt::Windows::UI::ViewManagement::InputPane g_inputPane{nullptr};
static winrt::event_token g_ecTextRequested{};
static winrt::event_token g_ecSelectionRequested{};
static winrt::event_token g_ecTextUpdating{};
static winrt::event_token g_ecSelectionUpdating{};
static winrt::event_token g_ecLayoutRequested{};
static winrt::event_token g_ecFocusRemoved{};
static winrt::event_token g_modsKeyDownToken{};
static bool g_modsKeyDownRegistered = false;
static bool g_modsUsingEditContext = false;

static void RegisterCharacterFallback() {
    if (!g_modsCharWindow || g_modsCharRegistered) return;
    try {
        g_modsCharToken = g_modsCharWindow.CharacterReceived(
            [](winrt::Windows::UI::Core::CoreWindow const&,
               winrt::Windows::UI::Core::CharacterReceivedEventArgs const& args) {
                if (!g_modsSearchCapturing.load()) return;
                const wchar_t ch = static_cast<wchar_t>(args.KeyCode());
                std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                if (ch == 8) {
                    if (!g_modsSearchBuffer.empty()) {
                        g_modsSearchBuffer.pop_back();
                        g_modsSearchDirty = true;
                    }
                } else if (ch >= 32 && ch != 127 && g_modsSearchBuffer.size() < 64) {
                    g_modsSearchBuffer.push_back(ch);
                    g_modsSearchDirty = true;
                }
            });
        g_modsCharRegistered = true;
    } catch (...) {
        WriteLogF(L"Mods search: CharacterReceived fallback registration failed, typing will not work");
    }
}

static void CreateModsEditContext() {
    using namespace winrt::Windows::UI::Text::Core;
    try {
        auto manager = CoreTextServicesManager::GetForCurrentView();
        g_editContext = manager.CreateEditContext();
        g_editContext.InputPaneDisplayPolicy(CoreTextInputPaneDisplayPolicy::Manual);
        g_editContext.InputScope(CoreTextInputScope::Search);

        g_ecTextRequested = g_editContext.TextRequested(
            [](auto&&, CoreTextTextRequestedEventArgs const& args) {
                auto request = args.Request();
                auto range = request.Range();
                std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                const int len = static_cast<int>(g_modsSearchBuffer.size());
                const int s = (std::max)(0, (std::min)(range.StartCaretPosition, len));
                const int e = (std::max)(s, (std::min)(range.EndCaretPosition, len));
                request.Text(winrt::hstring(std::wstring_view(g_modsSearchBuffer).substr(s, e - s)));
            });

        g_ecSelectionRequested = g_editContext.SelectionRequested(
            [](auto&&, CoreTextSelectionRequestedEventArgs const& args) {
                CoreTextRange r{ g_modsCaret, g_modsCaret };
                args.Request().Selection(r);
            });

        g_ecTextUpdating = g_editContext.TextUpdating(
            [](auto&&, CoreTextTextUpdatingEventArgs const& args) {
                const auto range = args.Range();
                bool sawNewline = false;
                std::wstring incoming;
                for (wchar_t c : std::wstring_view(args.Text())) {
                    if (c == L'\r' || c == L'\n') { sawNewline = true; continue; }
                    if (c == L'\t') continue;
                    incoming.push_back(c);
                }
                {
                    std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                    const int len = static_cast<int>(g_modsSearchBuffer.size());
                    const int s = (std::max)(0, (std::min)(range.StartCaretPosition, len));
                    const int e = (std::max)(s, (std::min)(range.EndCaretPosition, len));
                    g_modsSearchBuffer = g_modsSearchBuffer.substr(0, s) + incoming + g_modsSearchBuffer.substr(e);
                    if (g_modsSearchBuffer.size() > 64) g_modsSearchBuffer.resize(64);
                    const int newLen = static_cast<int>(g_modsSearchBuffer.size());
                    const auto sel = args.NewSelection();
                    g_modsCaret = (std::max)(0, (std::min)(sel.EndCaretPosition, newLen));
                    g_modsSearchDirty = true;
                }
                if (sawNewline) g_modsSearchSubmit.store(true);
                args.Result(CoreTextTextUpdatingResult::Succeeded);
            });

        g_ecSelectionUpdating = g_editContext.SelectionUpdating(
            [](auto&&, CoreTextSelectionUpdatingEventArgs const& args) {
                g_modsCaret = args.Selection().EndCaretPosition;
                args.Result(CoreTextSelectionUpdatingResult::Succeeded);
            });

        g_ecLayoutRequested = g_editContext.LayoutRequested(
            [](auto&&, CoreTextLayoutRequestedEventArgs const& args) {
                winrt::Windows::Foundation::Rect rect{ 0.0f, 0.0f, 1.0f, 1.0f };
                if (g_modsCharWindow) rect = g_modsCharWindow.Bounds();
                auto bounds = args.Request().LayoutBounds();
                bounds.TextBounds(rect);
                bounds.ControlBounds(rect);
            });

        g_ecFocusRemoved = g_editContext.FocusRemoved(
            [](auto&&, auto&&) { g_modsEditFocusRemoved.store(true); });

        // the Xbox on-screen keyboard delivers Backspace/Enter as key events rather
        // than through the edit context, so catch them here and keep the context in sync
        if (g_modsCharWindow) {
            g_modsKeyDownToken = g_modsCharWindow.KeyDown(
                [](winrt::Windows::UI::Core::CoreWindow const&,
                   winrt::Windows::UI::Core::KeyEventArgs const& args) {
                    if (!g_modsSearchCapturing.load()) return;
                    const auto vk = args.VirtualKey();
                    if (vk == winrt::Windows::System::VirtualKey::Back) {
                        int newCaret = 0;
                        bool changed = false;
                        {
                            std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                            int caret = (std::max)(0, (std::min)(g_modsCaret, static_cast<int>(g_modsSearchBuffer.size())));
                            if (caret > 0) {
                                g_modsSearchBuffer.erase(caret - 1, 1);
                                g_modsCaret = caret - 1;
                                newCaret = g_modsCaret;
                                changed = true;
                                g_modsSearchDirty = true;
                            }
                        }
                        if (changed && g_editContext) {
                            try {
                                using namespace winrt::Windows::UI::Text::Core;
                                g_editContext.NotifyTextChanged(CoreTextRange{ newCaret, newCaret + 1 }, 0, CoreTextRange{ newCaret, newCaret });
                                g_editContext.NotifySelectionChanged(CoreTextRange{ newCaret, newCaret });
                            } catch (...) {}
                        }
                        args.Handled(true);
                    } else if (vk == winrt::Windows::System::VirtualKey::Enter) {
                        g_modsSearchSubmit.store(true);
                        args.Handled(true);
                    }
                });
            g_modsKeyDownRegistered = true;
        }

        // all of these throw once the view is gone, every one is best effort
        try { g_inputPane = winrt::Windows::UI::ViewManagement::InputPane::GetForCurrentView(); } catch (...) {}
        g_modsUsingEditContext = true;
    } catch (...) {
        g_editContext = nullptr;
        g_modsUsingEditContext = false;
    }
}

static void BeginModsSearchCapture(ICoreWindow* window) {
    if (!g_modsCharWindow) {
        try {
            winrt::Windows::UI::Core::CoreWindow w{ nullptr };
            winrt::copy_from_abi(w, window);
            g_modsCharWindow = w;
        } catch (...) {
            WriteLogF(L"Mods search: could not adopt the CoreWindow, keyboard capture is unavailable");
        }
    }
    CreateModsEditContext();
    if (!g_modsUsingEditContext) {
        RegisterCharacterFallback();
    }
}

static void EndModsSearchCapture() {
    // teardown, every winrt call here throws once the view is gone
    g_modsSearchCapturing.store(false);
    if (g_modsUsingEditContext && g_editContext) {
        try { g_editContext.NotifyFocusLeave(); } catch (...) {}
        if (g_inputPane) { try { g_inputPane.TryHide(); } catch (...) {} }
        try {
            g_editContext.TextRequested(g_ecTextRequested);
            g_editContext.SelectionRequested(g_ecSelectionRequested);
            g_editContext.TextUpdating(g_ecTextUpdating);
            g_editContext.SelectionUpdating(g_ecSelectionUpdating);
            g_editContext.LayoutRequested(g_ecLayoutRequested);
            g_editContext.FocusRemoved(g_ecFocusRemoved);
        } catch (...) {}
    }
    g_editContext = nullptr;
    g_inputPane = nullptr;
    g_modsUsingEditContext = false;

    if (g_modsKeyDownRegistered && g_modsCharWindow) {
        try { g_modsCharWindow.KeyDown(g_modsKeyDownToken); } catch (...) {}
    }
    g_modsKeyDownRegistered = false;
    g_modsKeyDownToken = {};

    if (g_modsCharRegistered && g_modsCharWindow) {
        try { g_modsCharWindow.CharacterReceived(g_modsCharToken); } catch (...) {}
    }
    g_modsCharRegistered = false;
    g_modsCharToken = {};
    g_modsCharWindow = nullptr;

    std::lock_guard<std::mutex> lk(g_modsSearchMutex);
    g_modsSearchBuffer.clear();
    g_modsCaret = 0;
    g_modsSearchDirty = false;
}

static void ModsSearchBeginInput() {
    // same as the teardown above, these are advisory and throw when the pane is gone
    g_modsEditFocusRemoved.store(false);
    g_modsSearchSubmit.store(false);
    if (g_modsUsingEditContext && g_editContext) {
        int len = 0;
        { std::lock_guard<std::mutex> lk(g_modsSearchMutex); g_modsCaret = static_cast<int>(g_modsSearchBuffer.size()); len = g_modsCaret; }
        try {
            using namespace winrt::Windows::UI::Text::Core;
            g_editContext.NotifyFocusEnter();
            g_editContext.NotifyTextChanged(CoreTextRange{ 0, 0 }, len, CoreTextRange{ len, len });
            g_editContext.NotifySelectionChanged(CoreTextRange{ len, len });
        } catch (...) {}
        if (g_inputPane) { try { g_inputPane.TryShow(); } catch (...) {} }
    } else {
        g_modsSearchCapturing.store(true);
    }
}

static void ModsSearchEndInput() {
    if (g_modsUsingEditContext && g_editContext) {
        try { g_editContext.NotifyFocusLeave(); } catch (...) {}
        if (g_inputPane) { try { g_inputPane.TryHide(); } catch (...) {} }
    } else {
        g_modsSearchCapturing.store(false);
    }
}

static bool ModsOnScreenKeyboardVisible() {
    if (!g_modsUsingEditContext || !g_inputPane) return false;
    try { return g_inputPane.Visible(); } catch (...) { return false; }
}

void ShowModsPage(
    ICoreWindow* window,
    AuthScreenRenderer* renderer,
    AuthUiState& state,
    const std::wstring& runtimeRoot) {
    compat::RefreshAsync();
    state.showMainMenu = false;
    state.showModsPage = true;
    state.title = L"Bandit Launcher";
    state.selectedModsTab = 0;
    state.selectedModIndex = 0;
    state.modsFocus = 0;
    state.modsScrollRow = 0;
    state.modsTargetOpen = false;
    state.modsSearchEditing = false;
    state.modsDetailOpen = false;
    state.modsDetailScroll = 0;
    state.modsSearchQuery.clear();
    state.status = Tr(L"Loading installed mods");
    state.modsTargets = LoadVersionCatalog(runtimeRoot);
    SetModsTargetFromProfile(state, runtimeRoot, GetActiveProfileId(runtimeRoot));
    LoadModsTab(state, runtimeRoot);

    StartIconWorker();
    BeginModsSearchCapture(window);
    std::wstring loadedQuery = state.modsSearchQuery;

    bool upWasDown = false;
    bool downWasDown = false;
    bool leftWasDown = false;
    bool rightWasDown = false;
    bool selectWasDown = false;
    bool enterWasDown = false;
    bool backWasDown = false;
    bool pageUpWasDown = false;
    bool pageDownWasDown = false;
    bool xWasDown = false;
    bool yWasDown = false;
    bool wasOskVisible = false;
    float lastMouseX = -100000.0f;
    float lastMouseY = -100000.0f;

    auto enterSearch = [&]() {
        {
            std::lock_guard<std::mutex> lk(g_modsSearchMutex);
            g_modsSearchBuffer = state.modsSearchQuery;
            g_modsSearchDirty = false;
        }
        state.modsFocus = 1;
        state.modsSearchEditing = false;
    };

    auto commitSearch = [&]() {
        std::wstring buf;
        {
            std::lock_guard<std::mutex> lk(g_modsSearchMutex);
            buf = g_modsSearchBuffer;
        }
        if (raccoon_walk::IsCallWord(buf) && renderer &&
            !raccoon_walk::Walking(state.raccoonStartedAt, GetTickCount64(), renderer->Width(), renderer->Height())) {
            state.raccoonStartedAt = GetTickCount64();
            WriteLog(L"Mods search called the raccoon");
        }
        if (buf != loadedQuery) {
            state.modsSearchQuery = buf;
            LoadModsTab(state, runtimeRoot);
            loadedQuery = buf;
        }
    };

    auto ensureSelectionVisible = [&]() {
        const int rowsVisible = g_modsRowsVisible.load();
        const int selRow = state.selectedModIndex / 2;
        if (selRow < state.modsScrollRow) state.modsScrollRow = selRow;
        if (selRow >= state.modsScrollRow + rowsVisible) state.modsScrollRow = selRow - rowsVisible + 1;
        if (state.modsScrollRow < 0) state.modsScrollRow = 0;
    };

    auto applyTargetIndex = [&](int idx) {
        EnsureModsTargetState(state, runtimeRoot);
        if (state.modsTargets.empty()) return;
        const int total = static_cast<int>(state.modsTargets.size());
        idx = (idx % total + total) % total;
        state.modsBrowseTargetId = state.modsTargets[static_cast<size_t>(idx)].targetId;
        LoadModsTab(state, runtimeRoot);
        state.modsFocus = 3;
        state.selectedModIndex = 0;
        state.modsScrollRow = 0;
        loadedQuery = state.modsSearchQuery;
        state.status = TrFormat(L"New profiles will use {0}", { TargetProfileText(CurrentModsTarget(state)) });
    };

    auto loadMore = [&]() {
        if (state.modsExhausted || !ModsTabAt(state.selectedModsTab).searchesSource || g_browseJob.valid()) return;
        RequestBrowseJob(state, runtimeRoot, true);
    };

    auto selectTab = [&](int tab) {
        if (tab == state.selectedModsTab) return;
        state.selectedModsTab = tab;
        state.modsTargetOpen = false;
        LoadModsTab(state, runtimeRoot);
        loadedQuery = state.modsSearchQuery;
    };

    auto selectSource = [&](ModSource source) {
        if (source == state.modsSource) return;
        state.modsSource = source;
        modsource::SetCurrent(source);
        state.modsTargetOpen = false;
        LoadModsTab(state, runtimeRoot);
        loadedQuery = state.modsSearchQuery;
    };

    state.modsSource = modsource::Current();
    WriteLog(L"Mods page opened");
    int lastEnsuredSel = -1;
    while (true) {
        PollBrowseJob(state);
        g_modsSearchCapturing.store(state.modsSearchEditing || state.modsRenaming || state.modsProfileSearchEditing);
        if (state.modsSearchEditing) {
            std::lock_guard<std::mutex> lk(g_modsSearchMutex);
            state.modsSearchQuery = g_modsSearchBuffer;
        }
        if (state.modsProfileOpen) {
            ProfileModInfoMap scanned;
            bool scanRunning = false;
            if (TakeProfileModScan(state.modsProfileId, scanned, scanRunning)) {
                state.modsProfileInfo = std::move(scanned);
                state.modsProfileChecking = scanRunning;
                RebuildProfileShown(state);
                KeepProfileSelectionVisible(state);
            }
        }
        if (state.modsProfileSearchEditing) {
            std::wstring typed;
            {
                std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                typed = g_modsSearchBuffer;
            }
            if (typed != state.modsProfileQuery) {
                state.modsProfileQuery = typed;
                RebuildProfileShown(state);
                state.modsProfileSel = 0;
                state.modsProfileScroll = 0;
            }
        }
        if (state.modsRenaming) {
            std::lock_guard<std::mutex> lk(g_modsSearchMutex);
            state.modsRenameText = g_modsSearchBuffer;
        }

        state.animation = static_cast<float>((GetTickCount64() % 100000) / 1000.0);
        RenderAuth(renderer, state);

        const bool upDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Up,
            ABI::Windows::System::VirtualKey_GamepadDPadUp,
            ABI::Windows::System::VirtualKey_GamepadLeftThumbstickUp
        });
        const bool downDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Down,
            ABI::Windows::System::VirtualKey_GamepadDPadDown,
            ABI::Windows::System::VirtualKey_GamepadLeftThumbstickDown
        });
        const bool leftDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Left,
            ABI::Windows::System::VirtualKey_GamepadDPadLeft,
            ABI::Windows::System::VirtualKey_GamepadLeftThumbstickLeft
        });
        const bool rightDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Right,
            ABI::Windows::System::VirtualKey_GamepadDPadRight,
            ABI::Windows::System::VirtualKey_GamepadLeftThumbstickRight
        });
        const bool selectDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Enter,
            ABI::Windows::System::VirtualKey_Space,
            ABI::Windows::System::VirtualKey_GamepadA
        });
        const bool enterDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Enter,
            ABI::Windows::System::VirtualKey_GamepadA
        });
        const bool backDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_Escape,
            ABI::Windows::System::VirtualKey_GamepadB
        });
        const bool pageUpDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_PageUp,
            ABI::Windows::System::VirtualKey_GamepadLeftShoulder
        });
        const bool pageDownDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_PageDown,
            ABI::Windows::System::VirtualKey_GamepadRightShoulder
        });
        const bool xDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_GamepadX,
            ABI::Windows::System::VirtualKey_Delete
        });
        const bool yDown = AnyVirtualKeyDown(window, {
            ABI::Windows::System::VirtualKey_GamepadY,
            ABI::Windows::System::VirtualKey_F2
        });

        if (backDown && !backWasDown && !state.modsDetailOpen && !state.modsProfileOpen && !state.modsTargetOpen && !g_installRunning.load()) {
            ++g_browseGeneration;
            g_browsePending.reset();
            WriteLog(L"Mods page closed");
            EndModsSearchCapture();
            StopIconWorker();
            state.showModsPage = false;
            state.showMainMenu = true;
            state.modsCards.clear();
            state.isError = false;
            return;
        }

        const int count = static_cast<int>(state.modsCards.size());

        const bool oskVisible = ModsOnScreenKeyboardVisible();
        const bool oskFocusRemoved = g_modsEditFocusRemoved.exchange(false);
        const bool submitRequested = g_modsSearchSubmit.exchange(false);
        if (state.modsFocus == 1 && state.modsSearchEditing &&
            (submitRequested || (wasOskVisible && !oskVisible) || oskFocusRemoved)) {
            commitSearch();
            ModsSearchEndInput();
            state.modsSearchEditing = false;
            state.modsFocus = state.modsCards.empty() ? 0 : 2;
            state.selectedModIndex = 0;
            state.modsScrollRow = 0;
        }
        if (state.modsProfileSearchEditing &&
            (submitRequested || (wasOskVisible && !oskVisible) || oskFocusRemoved)) {
            ModsSearchEndInput();
            state.modsProfileSearchEditing = false;
            state.modsProfileSel = 0;
            state.modsProfileScroll = 0;
            state.modsProfileFocus = state.modsProfileShown.empty() ? profilefocus::kSearch : profilefocus::kGrid;
        }
        if (state.modsRenaming &&
            (submitRequested || (wasOskVisible && !oskVisible) || oskFocusRemoved)) {
            std::wstring buf;
            { std::lock_guard<std::mutex> lk(g_modsSearchMutex); buf = g_modsSearchBuffer; }
            while (!buf.empty() && (buf.front() == L' ' || buf.front() == L'\t')) buf.erase(buf.begin());
            while (!buf.empty() && (buf.back() == L' ' || buf.back() == L'\t' || buf.back() == L'\r' || buf.back() == L'\n')) buf.pop_back();
            ModsSearchEndInput();
            state.modsRenaming = false;
            if (!buf.empty() && !state.modsProfileBuiltin) {
                if (RenameProfile(runtimeRoot, state.modsProfileId, buf)) {
                    state.modsProfileName = buf;
                    if (state.activeProfileId == state.modsProfileId) state.activeProfileName = buf;
                    state.status = TrFormat(L"Renamed to {0}", { buf });
                    state.isError = false;
                } else {
                    state.status = Tr(L"Could not rename profile. Original name kept");
                    state.isError = true;
                }
            }
        }
        wasOskVisible = oskVisible;
        if (oskVisible) {
            upWasDown = upDown; downWasDown = downDown; leftWasDown = leftDown;
            rightWasDown = rightDown; selectWasDown = selectDown; enterWasDown = enterDown;
            backWasDown = backDown; pageUpWasDown = pageUpDown; pageDownWasDown = pageDownDown; xWasDown = xDown; yWasDown = yDown;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (g_installRunning.load()) {
            const std::wstring s = GetInstallStatus();
            state.status = s.empty() ? Tr(L"Installing...") : s;
            state.isError = false;
            upWasDown = upDown; downWasDown = downDown; leftWasDown = leftDown;
            rightWasDown = rightDown; selectWasDown = selectDown; enterWasDown = enterDown;
            backWasDown = backDown; pageUpWasDown = pageUpDown; pageDownWasDown = pageDownDown; xWasDown = xDown; yWasDown = yDown;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (g_installResultReady.exchange(false)) {
            const bool ok = g_installResultOk.load();
            const std::wstring s = GetInstallStatus();
            state.status = !s.empty() ? s : (ok ? Tr(L"Installed") : Tr(L"Install failed"));
            state.isError = !ok;
            if (ok && state.selectedModsTab == modstab::kProfiles) {
                LoadModsTab(state, runtimeRoot);
                loadedQuery = state.modsSearchQuery;
            }
            if (state.modsProfileOpen) {
                RefreshProfileModList(state, runtimeRoot);
                StartProfileScan(state, runtimeRoot);
            }
        }

        bool clickActivate = false;
        float wheelDelta = 0.0f;
        state.modsHoverTab = -1;
        state.modsHoverSource = -1;
        {
            LauncherMouse& launcherMouse = LauncherMouseInstance();
            if (launcherMouse.Visible()) {
                const float mx = launcherMouse.X();
                const float my = launcherMouse.Y();
                const int hid = renderer->HitTest(mx, my);
                const bool firstObservation = lastMouseX < -90000.0f;
                const bool moved = !firstObservation &&
                    (mx - lastMouseX > 0.5f || lastMouseX - mx > 0.5f ||
                     my - lastMouseY > 0.5f || lastMouseY - my > 0.5f);
                const bool clicked = launcherMouse.TakeClick();
                wheelDelta = launcherMouse.TakeWheel();
                lastMouseX = mx;
                lastMouseY = my;
                const bool apply = moved || clicked;

                if (state.modsProfileOpen) {
                    const int railCount = static_cast<int>(ProfileActions(state).size());
                    if (hid >= launchhit::kProfileRailBase && hid < launchhit::kProfileRailBase + railCount) {
                        if (apply) {
                            state.modsProfileFocus = profilefocus::kRail;
                            state.modsProfileRailSel = hid - launchhit::kProfileRailBase;
                        }
                        if (clicked) clickActivate = true;
                    } else if (hid == launchhit::kSearch) {
                        if (apply) state.modsProfileFocus = profilefocus::kSearch;
                        if (clicked) clickActivate = true;
                    } else if (hid >= launchhit::kProfileGridBase) {
                        const int gridIndex = hid - launchhit::kProfileGridBase;
                        if (apply && gridIndex >= 0 && gridIndex < static_cast<int>(state.modsProfileShown.size())) {
                            state.modsProfileFocus = profilefocus::kGrid;
                            state.modsProfileSel = gridIndex;
                        }
                        if (clicked && !state.modsProfileBuiltin) clickActivate = true;
                    } else if (hid == launchhit::kBack && clicked) {
                        StopProfileModScan();
                        state.modsProfileOpen = false;
                        state.status.clear();
                    }
                } else if (state.modsDetailOpen) {
                    if (hid == launchhit::kDetailInstall && clicked) {
                        clickActivate = true;
                    } else if (hid == launchhit::kBack && clicked) {
                        state.modsDetailOpen = false;
                        state.status.clear();
                    }
                } else if (state.modsTargetOpen) {
                    if (hid >= launchhit::kTargetItemBase && hid < launchhit::kProfileGridBase) {
                        const int targetIndex = hid - launchhit::kTargetItemBase;
                        if (apply && targetIndex >= 0 && targetIndex < static_cast<int>(state.modsTargets.size())) {
                            state.modsTargetSel = targetIndex;
                        }
                        if (clicked) clickActivate = true;
                    } else if (hid == launchhit::kTarget && clicked) {
                        state.modsTargetOpen = false;
                    }
                } else {
                    if (hid == launchhit::kBack && clicked) {
                        ++g_browseGeneration;
            g_browsePending.reset();
            WriteLog(L"Mods page closed");
                        EndModsSearchCapture();
                        StopIconWorker();
                        state.showModsPage = false;
                        state.showMainMenu = true;
                        state.modsCards.clear();
                        state.isError = false;
                        return;
                    }
                    if (hid >= launchhit::kTabBase && hid < launchhit::kTabBase + modstab::kCount) {
                        const int tabIndex = hid - launchhit::kTabBase;
                        state.modsHoverTab = tabIndex;
                        if (apply) state.modsFocus = 0;
                        if (clicked) {
                            selectTab(tabIndex);
                            state.modsFocus = 0;
                        }
                    } else if (hid >= launchhit::kSourceBase && hid < launchhit::kSourceBase + 2) {
                        const int sourceIndex = hid - launchhit::kSourceBase;
                        state.modsHoverSource = sourceIndex;
                        if (apply) state.modsFocus = 4;
                        if (clicked) {
                            selectSource(sourceIndex == 1 ? ModSource::CurseForge : ModSource::Modrinth);
                            state.modsFocus = 4;
                        }
                    } else if (hid == launchhit::kTarget) {
                        if (apply) state.modsFocus = 3;
                        if (clicked) clickActivate = true;
                    } else if (hid == launchhit::kSearch) {
                        if (apply) state.modsFocus = 1;
                        if (clicked) clickActivate = true;
                    } else if (hid >= launchhit::kCardBase && hid < launchhit::kTargetItemBase) {
                        const int cardIndex = hid - launchhit::kCardBase;
                        if (apply && cardIndex >= 0 && cardIndex < count) {
                            state.modsFocus = 2;
                            state.selectedModIndex = cardIndex;
                            ensureSelectionVisible();
                        }
                        if (clicked) clickActivate = true;
                    }
                }
            }
        }

        if (state.modsProfileOpen) {
            const std::vector<ProfileAction> actions = ProfileActions(state);
            const int railCount = static_cast<int>(actions.size());
            state.modsProfileRailSel = (std::max)(0, (std::min)(state.modsProfileRailSel, railCount - 1));
            const int pmTotal = static_cast<int>(state.modsProfileShown.size());
            const int pmRows = (std::max)(1, g_profileRowsVisible.load());
            const bool hasMods = !state.modsProfileMods.empty();
            const int focus = state.modsProfileFocus;
            const bool pressA = (selectDown && !selectWasDown) || (enterDown && !enterWasDown) || clickActivate;
            if (focus == profilefocus::kGrid && pmTotal == 0) state.modsProfileFocus = hasMods ? profilefocus::kSearch : profilefocus::kRail;
            if (focus == profilefocus::kSearch && !hasMods) state.modsProfileFocus = profilefocus::kRail;

            auto selectedMod = [&]() { return ProfileSelectedMod(state); };
            auto removeSelected = [&]() {
                const int mod = selectedMod();
                if (mod < 0) return;
                const std::wstring jar = state.modsProfileMods[static_cast<size_t>(mod)];
                const std::wstring title = ProfileModTitle(state, static_cast<size_t>(mod));
                const int removed = RemoveProfileModAndUnusedDependencies(runtimeRoot, state.modsProfileId, jar);
                RefreshProfileModList(state, runtimeRoot);
                const int newTotal = static_cast<int>(state.modsProfileShown.size());
                if (state.modsProfileSel >= newTotal) state.modsProfileSel = (std::max)(0, newTotal - 1);
                KeepProfileSelectionVisible(state);
                state.status = removed > 1
                    ? (removed == 2 ? TrFormat(L"Removed {0} and 1 unused dependency", { title })
                                    : TrFormat(L"Removed {0} and {1} unused dependencies", { title, std::to_wstring(removed - 1) }))
                    : (removed == 0 ? TrFormat(L"Could not remove {0}", { title }) : TrFormat(L"Removed {0}", { title }));
                state.isError = removed == 0;
            };
            auto toggleSelected = [&]() {
                const int mod = selectedMod();
                if (mod < 0) return;
                const std::wstring jar = state.modsProfileMods[static_cast<size_t>(mod)];
                const std::wstring title = ProfileModTitle(state, static_cast<size_t>(mod));
                const bool turnOn = ProfileModOff(state, static_cast<size_t>(mod));
                if (SetProfileModEnabled(runtimeRoot, state.modsProfileId, jar, turnOn)) {
                    RefreshProfileModList(state, runtimeRoot);
                    state.status = turnOn ? TrFormat(L"Turned on {0}", { title }) : TrFormat(L"Turned off {0}", { title });
                    state.isError = false;
                } else {
                    state.status = TrFormat(L"Could not change {0}", { title });
                    state.isError = true;
                }
            };
            auto beginTyping = [&](const std::wstring& text) {
                {
                    std::lock_guard<std::mutex> lk(g_modsSearchMutex);
                    g_modsSearchBuffer = text;
                    g_modsCaret = static_cast<int>(g_modsSearchBuffer.size());
                }
                ModsSearchBeginInput();
            };
            auto runAction = [&](ProfileAction action) {
                switch (action) {
                case ProfileAction::Play:
                    if (!SetActiveProfileId(runtimeRoot, state.modsProfileId)) {
                        state.status = Tr(L"Could not save active profile");
                        state.isError = true;
                        return;
                    }
                    state.activeProfileId = state.modsProfileId;
                    state.activeProfileName = state.modsProfileName;
                    SetModsTargetFromProfile(state, runtimeRoot, state.modsProfileId);
                    state.status = TrFormat(L"Play will use {0}", { state.modsProfileName });
                    state.isError = false;
                    return;
                case ProfileAction::Update: {
                    std::vector<ProfileModUpdate> updates;
                    for (size_t i = 0; i < state.modsProfileMods.size(); ++i) {
                        if (ProfileModHasUpdate(state, i)) updates.push_back(MakeProfileModUpdate(state, i));
                    }
                    if (!updates.empty()) {
                        StartProfileUpdateJob(state, runtimeRoot, updates);
                    } else if (!state.modsProfileChecking) {
                        StartProfileScan(state, runtimeRoot);
                        state.status.clear();
                    }
                    return;
                }
                case ProfileAction::Controller:
                    state.modsProfileControllerModEnabled = !state.modsProfileControllerModEnabled;
                    if (!SetProfileControllerModEnabled(runtimeRoot, state.modsProfileId, state.modsProfileControllerModEnabled)) {
                        state.modsProfileControllerModEnabled = !state.modsProfileControllerModEnabled;
                        state.status = Tr(L"Could not save controller setting");
                        state.isError = true;
                        return;
                    }
                    if (state.modsProfileControllerModEnabled) {
                        const int removed = DeleteControlifyModsFromDir(ProfileModsDir(runtimeRoot, state.modsProfileId));
                        RefreshProfileModList(state, runtimeRoot);
                        state.status = removed > 0
                            ? Tr(L"Bandit controller mod enabled and Controlify removed")
                            : Tr(L"Bandit controller mod will be forced on launch");
                    } else {
                        const int removed = DeleteBanditControllerModsFromDir(ProfileModsDir(runtimeRoot, state.modsProfileId));
                        RefreshProfileModList(state, runtimeRoot);
                        state.status = removed > 0
                            ? Tr(L"Bandit controller mod disabled and removed")
                            : Tr(L"Bandit controller mod disabled");
                    }
                    state.isError = false;
                    return;
                case ProfileAction::Rename:
                    state.modsRenameText = state.modsProfileName;
                    state.modsRenaming = true;
                    beginTyping(state.modsProfileName);
                    return;
                case ProfileAction::Duplicate: {
                    const std::wstring copyName = TrFormat(L"{0} copy", { state.modsProfileName });
                    const std::wstring copyId = DuplicateProfile(runtimeRoot, state.modsProfileId, copyName);
                    if (copyId.empty()) {
                        state.status = TrFormat(L"Could not duplicate {0}", { state.modsProfileName });
                        state.isError = true;
                        return;
                    }
                    LoadModsTab(state, runtimeRoot);
                    OpenProfile(state, runtimeRoot, copyId, copyName);
                    state.status = TrFormat(L"Made {0}. Pick Rename to change its name.", { copyName });
                    state.isError = false;
                    return;
                }
                case ProfileAction::Backup: {
                    std::wstring backupDir;
                    if (BackupProfile(runtimeRoot, state.modsProfileId, backupDir)) {
                        LoadModsTab(state, runtimeRoot);
                        state.status = TrFormat(L"Backed up {0}", { state.modsProfileName });
                        state.isError = false;
                    } else {
                        state.status = TrFormat(L"Could not back up {0}", { state.modsProfileName });
                        state.isError = true;
                    }
                    return;
                }
                case ProfileAction::Export: {
                    std::wstring exportError;
                    const std::wstring exportPath = DefaultProfileExportPath(runtimeRoot, state.modsProfileId);
                    if (ExportProfileMrpack(runtimeRoot, state.modsProfileId, exportPath, exportError)) {
                        state.status = TrFormat(L"Exported {0}. Download the .mrpack from Remote Files on your PC.", { state.modsProfileName });
                        state.isError = false;
                    } else {
                        state.status = exportError.empty() ? Tr(L"Could not export profile pack") : exportError;
                        state.isError = true;
                    }
                    return;
                }
                case ProfileAction::Delete: {
                    const std::wstring gone = state.modsProfileName;
                    const bool deleted = DeleteProfile(runtimeRoot, state.modsProfileId);
                    StopProfileModScan();
                    state.modsProfileOpen = false;
                    LoadModsTab(state, runtimeRoot);
                    state.status = deleted ? TrFormat(L"Deleted {0}. Use Undo deleted profile to restore it.", { gone }) : TrFormat(L"Could not delete {0}", { gone });
                    state.isError = !deleted;
                    return;
                }
                }
            };

            if (backDown && !backWasDown) {
                StopProfileModScan();
                state.modsProfileOpen = false;
                state.status.clear();
            } else if (state.modsProfileFocus == profilefocus::kRail && upDown && !upWasDown) {
                if (state.modsProfileRailSel > 0) --state.modsProfileRailSel;
            } else if (state.modsProfileFocus == profilefocus::kRail && downDown && !downWasDown) {
                if (state.modsProfileRailSel + 1 < railCount) ++state.modsProfileRailSel;
            } else if (state.modsProfileFocus == profilefocus::kRail && rightDown && !rightWasDown) {
                if (hasMods) state.modsProfileFocus = profilefocus::kSearch;
            } else if (state.modsProfileFocus == profilefocus::kSearch && leftDown && !leftWasDown) {
                state.modsProfileFocus = profilefocus::kRail;
            } else if (state.modsProfileFocus == profilefocus::kSearch && downDown && !downWasDown) {
                if (pmTotal > 0) {
                    state.modsProfileFocus = profilefocus::kGrid;
                    state.modsProfileSel = (std::min)(state.modsProfileScroll * 2, pmTotal - 1);
                }
            } else if (state.modsProfileFocus == profilefocus::kGrid && upDown && !upWasDown) {
                if (state.modsProfileSel < 2) state.modsProfileFocus = profilefocus::kSearch;
                else { state.modsProfileSel -= 2; KeepProfileSelectionVisible(state); }
            } else if (state.modsProfileFocus == profilefocus::kGrid && downDown && !downWasDown) {
                if (state.modsProfileSel + 2 < pmTotal) state.modsProfileSel += 2;
                else if (state.modsProfileSel / 2 < (pmTotal - 1) / 2) state.modsProfileSel = pmTotal - 1;
                KeepProfileSelectionVisible(state);
            } else if (state.modsProfileFocus == profilefocus::kGrid && leftDown && !leftWasDown) {
                if (state.modsProfileSel % 2 == 1) --state.modsProfileSel;
                else state.modsProfileFocus = profilefocus::kRail;
            } else if (state.modsProfileFocus == profilefocus::kGrid && rightDown && !rightWasDown) {
                if (state.modsProfileSel % 2 == 0 && state.modsProfileSel + 1 < pmTotal) ++state.modsProfileSel;
            } else if (state.modsProfileFocus == profilefocus::kGrid && pageDownDown && !pageDownWasDown) {
                state.modsProfileSel = (std::min)(pmTotal - 1, state.modsProfileSel + pmRows * 2);
                KeepProfileSelectionVisible(state);
            } else if (state.modsProfileFocus == profilefocus::kGrid && pageUpDown && !pageUpWasDown) {
                state.modsProfileSel = (std::max)(0, state.modsProfileSel - pmRows * 2);
                KeepProfileSelectionVisible(state);
            } else if (state.modsProfileFocus == profilefocus::kGrid && xDown && !xWasDown && !state.modsProfileBuiltin) {
                removeSelected();
            } else if (state.modsProfileFocus == profilefocus::kGrid && yDown && !yWasDown && !state.modsProfileBuiltin) {
                const int mod = selectedMod();
                if (mod >= 0 && ProfileModHasUpdate(state, static_cast<size_t>(mod))) {
                    StartProfileUpdateJob(state, runtimeRoot, { MakeProfileModUpdate(state, static_cast<size_t>(mod)) });
                } else if (mod >= 0) {
                    state.status = TrFormat(L"{0} is up to date", { ProfileModTitle(state, static_cast<size_t>(mod)) });
                    state.isError = false;
                }
            } else if (pressA) {
                if (state.modsProfileFocus == profilefocus::kGrid) {
                    if (!state.modsProfileBuiltin) toggleSelected();
                } else if (state.modsProfileFocus == profilefocus::kSearch) {
                    state.modsProfileSearchEditing = true;
                    beginTyping(state.modsProfileQuery);
                } else if (state.modsProfileRailSel < railCount) {
                    runAction(actions[static_cast<size_t>(state.modsProfileRailSel)]);
                }
            }
            if (wheelDelta != 0.0f && pmTotal > 0) {
                const int wheelNotches = static_cast<int>(wheelDelta > 0.0f ? (wheelDelta + 0.5f) : (wheelDelta - 0.5f));
                if (wheelNotches != 0) {
                    const int profileTotalRows = (pmTotal + 1) / 2;
                    const int maxProfileScroll = (std::max)(0, profileTotalRows - pmRows);
                    int nextScroll = state.modsProfileScroll - wheelNotches;
                    if (nextScroll < 0) nextScroll = 0;
                    if (nextScroll > maxProfileScroll) nextScroll = maxProfileScroll;
                    state.modsProfileScroll = nextScroll;
                }
            }
            upWasDown = upDown; downWasDown = downDown; leftWasDown = leftDown;
            rightWasDown = rightDown; selectWasDown = selectDown; enterWasDown = enterDown;
            backWasDown = backDown; pageUpWasDown = pageUpDown; pageDownWasDown = pageDownDown; xWasDown = xDown; yWasDown = yDown;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (state.modsDetailOpen) {
            {
                std::lock_guard<std::mutex> lk(g_detailMutex);
                if (g_detailReadyId == state.modsDetailReqId) {
                    state.modsDetailBody = g_detailBody;
                    state.modsDetailBold = g_detailBold;
                    state.modsDetailHead = g_detailHead;
                    state.modsDetailMeta = g_detailMeta;
                    state.modsDetailLoading = false;
                }
            }
            if (backDown && !backWasDown) {
                state.modsDetailOpen = false;
                state.status.clear();
            } else if ((selectDown && !selectWasDown) || (enterDown && !enterWasDown) || clickActivate) {
                LaunchTarget packTarget;
                if (state.modsCompatWarn && !state.modsCompatAcked) {
                    state.modsCompatAcked = true;
                    state.status = Tr(L"Press install again to add it anyway");
                    state.isError = false;
                } else if (!IsBanditPack(state.modsDetailCard)) {
                    StartInstallJob(state.modsDetailCard, runtimeRoot, CurrentModsTarget(state));
                } else if (FindBanditPackTarget(state.modsTargets, packTarget)) {
                    StartInstallJob(state.modsDetailCard, runtimeRoot, packTarget);
                } else {
                    state.status = Tr(L"This launcher build has no Minecraft version the Bandit Pack can use");
                    state.isError = true;
                }
            } else if (upDown && !upWasDown) {
                state.modsDetailScroll = (std::max)(0, state.modsDetailScroll - 2);
            } else if (downDown && !downWasDown) {
                state.modsDetailScroll = (std::min)(g_detailMaxScroll.load(), state.modsDetailScroll + 2);
            } else if (pageDownDown && !pageDownWasDown) {
                state.modsDetailScroll = (std::min)(g_detailMaxScroll.load(), state.modsDetailScroll + 8);
            } else if (pageUpDown && !pageUpWasDown) {
                state.modsDetailScroll = (std::max)(0, state.modsDetailScroll - 8);
            }
            if (wheelDelta != 0.0f) {
                const int wheelNotches = static_cast<int>(wheelDelta > 0.0f ? (wheelDelta + 0.5f) : (wheelDelta - 0.5f));
                if (wheelNotches > 0) {
                    state.modsDetailScroll = (std::max)(0, state.modsDetailScroll - wheelNotches * 2);
                } else if (wheelNotches < 0) {
                    state.modsDetailScroll = (std::min)(g_detailMaxScroll.load(), state.modsDetailScroll + (-wheelNotches) * 2);
                }
            }
            upWasDown = upDown; downWasDown = downDown; leftWasDown = leftDown;
            rightWasDown = rightDown; selectWasDown = selectDown; enterWasDown = enterDown;
            backWasDown = backDown; pageUpWasDown = pageUpDown; pageDownWasDown = pageDownDown; xWasDown = xDown; yWasDown = yDown;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        if (wheelDelta != 0.0f && state.modsTargetOpen) {
            const int wheelNotches = static_cast<int>(wheelDelta > 0.0f ? (wheelDelta + 0.5f) : (wheelDelta - 0.5f));
            const int total = static_cast<int>(state.modsTargets.size());
            const int visible = (std::min)(total, kModsTargetRowsVisible);
            state.modsTargetScroll = (std::clamp)(state.modsTargetScroll - wheelNotches, 0, total - visible);
            wheelDelta = 0.0f;
        }

        if (wheelDelta != 0.0f && count > 0) {
            const int wheelNotches = static_cast<int>(wheelDelta > 0.0f ? (wheelDelta + 0.5f) : (wheelDelta - 0.5f));
            if (wheelNotches != 0) {
                const int rowsVisible = (std::max)(1, g_modsRowsVisible.load());
                const int totalRows = (count + 1) / 2;
                const int maxScrollRow = (std::max)(0, totalRows - rowsVisible);
                int nextScroll = state.modsScrollRow - wheelNotches;
                if (nextScroll < 0) nextScroll = 0;
                if (nextScroll > maxScrollRow) nextScroll = maxScrollRow;
                state.modsScrollRow = nextScroll;
                if (wheelNotches < 0 && state.modsScrollRow >= maxScrollRow) {
                    loadMore();
                }
            }
        }

        if (state.modsFocus == 4) {
            if (leftDown && !leftWasDown) selectSource(ModSource::Modrinth);
            if (rightDown && !rightWasDown) selectSource(ModSource::CurseForge);
            if ((downDown && !downWasDown) || (selectDown && !selectWasDown)) {
                state.modsFocus = 0;
            }
        } else if (state.modsFocus == 0) {
            if (upDown && !upWasDown) {
                if (state.selectedModsTab == modstab::kProfiles) {
                    state.modsFocus = 4;
                } else {
                    selectTab(state.selectedModsTab - 1);
                }
            }
            if (downDown && !downWasDown) {
                selectTab((state.selectedModsTab + 1) % modstab::kCount);
            }
            if ((rightDown && !rightWasDown) || (selectDown && !selectWasDown)) {
                state.modsFocus = 3;
            }
        } else if (state.modsFocus == 3) {
            if (state.modsTargetOpen) {
                const int total = static_cast<int>(state.modsTargets.size());
                if (upDown && !upWasDown) {
                    if (total > 0) state.modsTargetSel = (state.modsTargetSel - 1 + total) % total;
                    ScrollModsTargetIntoView(state);
                } else if (downDown && !downWasDown) {
                    if (total > 0) state.modsTargetSel = (state.modsTargetSel + 1) % total;
                    ScrollModsTargetIntoView(state);
                } else if (backDown && !backWasDown) {
                    state.modsTargetOpen = false;
                } else if ((selectDown && !selectWasDown) || (enterDown && !enterWasDown) || clickActivate) {
                    applyTargetIndex(state.modsTargetSel);
                    state.modsTargetOpen = false;
                }
            } else {
                if ((selectDown && !selectWasDown) || (enterDown && !enterWasDown) || clickActivate) {
                    EnsureModsTargetState(state, runtimeRoot);
                    state.modsTargetSel = (std::max)(0, ModsTargetIndex(state));
                    ScrollModsTargetIntoView(state);
                    state.modsTargetOpen = true;
                } else if ((leftDown && !leftWasDown) || (upDown && !upWasDown)) {
                    state.modsFocus = 0;
                } else if (downDown && !downWasDown) {
                    enterSearch();
                }
            }
        } else if (state.modsFocus == 1) {
            if (!state.modsSearchEditing) {
                if ((selectDown && !selectWasDown) || (enterDown && !enterWasDown) || clickActivate) {
                    state.modsSearchEditing = true;
                    ModsSearchBeginInput();
                } else if ((upDown && !upWasDown) || (leftDown && !leftWasDown)) {
                    state.modsFocus = 3;
                } else if (downDown && !downWasDown) {
                    if (!state.modsCards.empty()) {
                        state.modsFocus = 2;
                        state.selectedModIndex = 0;
                        state.modsScrollRow = 0;
                    } else {
                        state.modsFocus = 0;
                    }
                }
            } else {
                bool leaving = false;
                int nextFocus = 1;
                if (enterDown && !enterWasDown) {
                    leaving = true;
                    nextFocus = state.modsCards.empty() ? 1 : 2;
                } else if ((upDown && !upWasDown) || (leftDown && !leftWasDown)) {
                    leaving = true;
                    nextFocus = 3;
                } else if (downDown && !downWasDown) {
                    leaving = true;
                    nextFocus = state.modsCards.empty() ? 0 : 2;
                }
                if (leaving) {
                    commitSearch();
                    ModsSearchEndInput();
                    state.modsSearchEditing = false;
                    state.modsFocus = nextFocus;
                    if (nextFocus == 2) {
                        state.selectedModIndex = 0;
                        state.modsScrollRow = 0;
                    }
                }
            }
        } else {
            if (leftDown && !leftWasDown) {
                if (state.selectedModIndex % 2 == 0) {
                    state.modsFocus = 0;
                } else {
                    --state.selectedModIndex;
                }
            }
            if (rightDown && !rightWasDown && state.selectedModIndex + 1 < count) {
                ++state.selectedModIndex;
            }
            if (upDown && !upWasDown) {
                if (state.selectedModIndex < 2) {
                    state.modsFocus = 1;
                } else {
                    state.selectedModIndex -= 2;
                }
            }
            if (downDown && !downWasDown && state.selectedModIndex + 2 < count) {
                state.selectedModIndex += 2;
            }
            if (pageDownDown && !pageDownWasDown && count > 0) {
                const int step = g_modsRowsVisible.load() * 2;
                state.selectedModIndex = (std::min)(state.selectedModIndex + step, count - 1);
            }
            if (pageUpDown && !pageUpWasDown) {
                const int step = g_modsRowsVisible.load() * 2;
                state.selectedModIndex = (std::max)(state.selectedModIndex - step, 0);
            }

            if (count > 0 && ((downDown && !downWasDown) || (pageDownDown && !pageDownWasDown))) {
                const int lastRow = (count - 1) / 2;
                if (state.selectedModIndex / 2 >= lastRow) {
                    loadMore();
                }
            }

            if (state.modsFocus == 2 && state.selectedModIndex != lastEnsuredSel) {
                ensureSelectionVisible();
            }
            lastEnsuredSel = state.selectedModIndex;

            if (state.selectedModsTab == modstab::kProfiles && xDown && !xWasDown &&
                state.selectedModIndex >= 0 && state.selectedModIndex < count) {
                const ModCard& sel = state.modsCards[static_cast<size_t>(state.selectedModIndex)];
                if (sel.projectId == L"__profile__" && sel.filePath != kVanillaProfileId) {
                    const bool ok = DeleteProfile(runtimeRoot, sel.filePath);
                    const std::wstring deleted = sel.title;
                    LoadModsTab(state, runtimeRoot);
                    if (state.selectedModIndex >= static_cast<int>(state.modsCards.size())) {
                        state.selectedModIndex = (std::max)(0, static_cast<int>(state.modsCards.size()) - 1);
                    }
                    ensureSelectionVisible();
                    state.status = ok ? TrFormat(L"Deleted {0}. Use Undo deleted profile to restore it.", { deleted }) : TrFormat(L"Could not delete {0}", { deleted });
                    state.isError = !ok;
                }
            }

            if (((selectDown && !selectWasDown) || clickActivate) && state.selectedModIndex >= 0 && state.selectedModIndex < count) {
                ModCard selected = state.modsCards[static_cast<size_t>(state.selectedModIndex)];
                if (state.selectedModsTab == modstab::kProfiles) {
                    if (selected.projectId == L"__restore_deleted__") {
                        std::wstring restored;
                        if (RestoreProfileBackup(runtimeRoot, LatestProfileBackup(runtimeRoot, L"deleted"), true, restored)) {
                            LoadModsTab(state, runtimeRoot);
                            ensureSelectionVisible();
                            state.status = TrFormat(L"Restored {0}", { restored });
                            state.isError = false;
                        } else {
                            state.status = Tr(L"Could not restore deleted profile");
                            state.isError = true;
                        }
                    } else if (selected.projectId == L"__restore_backup__") {
                        std::wstring restored;
                        if (RestoreProfileBackup(runtimeRoot, LatestProfileBackup(runtimeRoot, L"manual"), false, restored)) {
                            LoadModsTab(state, runtimeRoot);
                            ensureSelectionVisible();
                            state.status = TrFormat(L"Restored backup {0}", { restored });
                            state.isError = false;
                        } else {
                            state.status = Tr(L"Could not restore profile backup");
                            state.isError = true;
                        }
                    } else if (selected.projectId == L"__new__") {
                        const LaunchTarget target = CurrentModsTarget(state);
                        const std::wstring pid = CreateAutoProfile(runtimeRoot, target);
                        if (pid.empty() || !SetActiveProfileId(runtimeRoot, pid)) {
                            state.status = Tr(L"Could not save the new active profile");
                            state.isError = true;
                            continue;
                        }
                        state.modsBrowseTargetId = target.targetId;
                        LoadModsTab(state, runtimeRoot);
                        ensureSelectionVisible();
                        state.status = Tr(L"New profile ready. Browse mods to fill it.");
                    } else if (selected.projectId == L"__profile__") {
                        SetModsTargetFromProfile(state, runtimeRoot, selected.filePath);
                        OpenProfile(state, runtimeRoot, selected.filePath, selected.title);
                        state.status.clear();
                        state.isError = false;
                    }
                } else {
                    state.modsDetailCard = selected;
                    state.modsDetailOpen = true;
                    state.modsDetailScroll = 0;
                    state.modsDetailBody.clear();
                    state.modsDetailBold.clear();
                    state.modsDetailHead.clear();
                    state.modsDetailMeta.clear();
                    state.modsDetailLoading = true;
                    state.modsDetailReqId = StartDetailFetch(selected);
                    ApplyCompatFlag(state, selected);
                    state.status.clear();
                    state.isError = false;
                }
            }
        }

        upWasDown = upDown;
        downWasDown = downDown;
        leftWasDown = leftDown;
        rightWasDown = rightDown;
        selectWasDown = selectDown;
        enterWasDown = enterDown;
        backWasDown = backDown;
        pageUpWasDown = pageUpDown;
        pageDownWasDown = pageDownDown;
        xWasDown = xDown; yWasDown = yDown;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}
