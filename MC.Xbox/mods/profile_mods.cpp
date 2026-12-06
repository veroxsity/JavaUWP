#include "profile_mods.h"

#include "http_client.h"
#include "launcher_common.h"
#include "profiles.h"
#include "runtime_manager.h"
#include "third_party/miniz/miniz.h"

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace {

using namespace winrt::Windows::Data::Json;

constexpr size_t kMaxMetaBytes = 1024 * 1024;
constexpr size_t kMaxIconBytes = 2 * 1024 * 1024;
constexpr size_t kModrinthBatch = 100;

struct ScanShared {
    std::mutex mutex;
    unsigned generation = 0;
    std::wstring profileId;
    ProfileModInfoMap info;
    bool running = false;
    bool fresh = false;
};

ScanShared g_scan;

struct JarEntry {
    std::wstring name;
    std::wstring path;
    unsigned long long size = 0;
    unsigned long long stamp = 0;
    std::string sha1;
    std::string published;
    std::string channel;
    ProfileModInfo info;
};

bool StillCurrent(unsigned generation) {
    std::lock_guard<std::mutex> lk(g_scan.mutex);
    return g_scan.generation == generation;
}

void Publish(unsigned generation, const std::vector<JarEntry>& jars, bool running) {
    std::lock_guard<std::mutex> lk(g_scan.mutex);
    if (g_scan.generation != generation) return;
    g_scan.info.clear();
    for (const JarEntry& jar : jars) g_scan.info[jar.name] = jar.info;
    g_scan.running = running;
    g_scan.fresh = true;
}

std::wstring Squash(const std::wstring& text) {
    std::wstring out;
    bool space = false;
    for (wchar_t ch : text) {
        if (std::iswspace(ch) || ch < 0x20) {
            space = !out.empty();
            continue;
        }
        if (space) out.push_back(L' ');
        space = false;
        out.push_back(ch);
    }
    return out;
}

std::wstring Field(const JsonObject& obj, const wchar_t* key) {
    if (!obj || !obj.HasKey(key) || obj.Lookup(key).ValueType() != JsonValueType::String) return L"";
    return obj.Lookup(key).GetString().c_str();
}

JsonObject ObjectField(const JsonObject& obj, const wchar_t* key) {
    if (!obj || !obj.HasKey(key) || obj.Lookup(key).ValueType() != JsonValueType::Object) return nullptr;
    return obj.Lookup(key).GetObject();
}

JsonObject ParseObject(const std::string& raw) {
    JsonObject parsed{ nullptr };
    if (JsonObject::TryParse(winrt::to_hstring(raw), parsed)) return parsed;
    std::string cleaned = raw;
    for (char& ch : cleaned) {
        if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
    }
    if (JsonObject::TryParse(winrt::to_hstring(cleaned), parsed)) return parsed;
    return nullptr;
}

JsonArray ParseArray(const std::string& raw) {
    JsonArray parsed{ nullptr };
    std::string cleaned = raw;
    for (char& ch : cleaned) {
        if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
    }
    if (JsonArray::TryParse(winrt::to_hstring(cleaned), parsed)) return parsed;
    return nullptr;
}

size_t ReadAt(void* opaque, mz_uint64 offset, void* data, size_t size) {
    FILE* file = static_cast<FILE*>(opaque);
    if (_fseeki64(file, static_cast<__int64>(offset), SEEK_SET) != 0) return 0;
    return fread(data, 1, size, file);
}

class JarReader {
public:
    explicit JarReader(const std::wstring& path) {
        if (_wfopen_s(&file_, path.c_str(), L"rb") != 0 || !file_) {
            file_ = nullptr;
            return;
        }
        if (_fseeki64(file_, 0, SEEK_END) != 0) return;
        const __int64 size = _ftelli64(file_);
        if (size <= 0) return;
        zip_.m_pRead = ReadAt;
        zip_.m_pIO_opaque = file_;
        open_ = mz_zip_reader_init(&zip_, static_cast<mz_uint64>(size), 0) != MZ_FALSE;
    }

    ~JarReader() {
        if (open_) mz_zip_reader_end(&zip_);
        if (file_) fclose(file_);
    }

    JarReader(const JarReader&) = delete;
    JarReader& operator=(const JarReader&) = delete;

    bool Read(std::string name, std::string& out, size_t limit = kMaxMetaBytes) {
        out.clear();
        if (!open_) return false;
        while (!name.empty() && (name.front() == '/' || name.rfind("./", 0) == 0)) {
            name.erase(0, name.front() == '/' ? 1 : 2);
        }
        if (name.empty()) return false;
        const int index = mz_zip_reader_locate_file(&zip_, name.c_str(), nullptr, 0);
        if (index < 0) return false;
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip_, static_cast<mz_uint>(index), &stat)) return false;
        if (stat.m_uncomp_size == 0 || stat.m_uncomp_size > limit) return false;
        size_t size = 0;
        void* bytes = mz_zip_reader_extract_to_heap(&zip_, static_cast<mz_uint>(index), &size, 0);
        if (!bytes) return false;
        out.assign(static_cast<const char*>(bytes), size);
        mz_free(bytes);
        return true;
    }

private:
    FILE* file_ = nullptr;
    mz_zip_archive zip_{};
    bool open_ = false;
};

std::string IconFromJson(const JsonObject& obj) {
    if (!obj || !obj.HasKey(L"icon")) return "";
    const IJsonValue value = obj.Lookup(L"icon");
    if (value.ValueType() == JsonValueType::String) return w2a(value.GetString().c_str());
    if (value.ValueType() != JsonValueType::Object) return "";
    std::string best;
    int bestSize = -1;
    for (const auto& pair : value.GetObject()) {
        if (pair.Value().ValueType() != JsonValueType::String) continue;
        const int size = _wtoi(pair.Key().c_str());
        const bool better = bestSize < 0 ||
            (size <= 256 && (bestSize > 256 || size > bestSize)) ||
            (size > 256 && bestSize > 256 && size < bestSize);
        if (better) {
            best = w2a(pair.Value().GetString().c_str());
            bestSize = size;
        }
    }
    return best;
}

bool ReadFabricInfo(JarReader& jar, ProfileModInfo& info, std::string& icon) {
    std::string raw;
    if (!jar.Read("fabric.mod.json", raw)) return false;
    const JsonObject root = ParseObject(raw);
    if (!root) return false;
    info.name = Field(root, L"name");
    info.description = Field(root, L"description");
    info.version = Field(root, L"version");
    icon = IconFromJson(root);
    if (info.name.empty()) info.name = Field(root, L"id");
    return true;
}

bool ReadQuiltInfo(JarReader& jar, ProfileModInfo& info, std::string& icon) {
    std::string raw;
    if (!jar.Read("quilt.mod.json", raw)) return false;
    const JsonObject loader = ObjectField(ParseObject(raw), L"quilt_loader");
    if (!loader) return false;
    const JsonObject metadata = ObjectField(loader, L"metadata");
    info.name = Field(metadata, L"name");
    info.description = Field(metadata, L"description");
    info.version = Field(loader, L"version");
    icon = IconFromJson(metadata);
    if (info.name.empty()) info.name = Field(loader, L"id");
    return true;
}

std::string TomlScalar(const std::string& text, size_t& pos) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
    if (pos >= text.size()) return "";
    for (const char* quote : { "'''", "\"\"\"" }) {
        if (text.compare(pos, 3, quote) == 0) {
            const size_t start = pos + 3;
            const size_t end = text.find(quote, start);
            pos = end == std::string::npos ? text.size() : end + 3;
            return text.substr(start, (end == std::string::npos ? text.size() : end) - start);
        }
    }
    if (text[pos] == '"' || text[pos] == '\'') {
        const char quote = text[pos];
        std::string out;
        for (++pos; pos < text.size() && text[pos] != quote && text[pos] != '\n'; ++pos) {
            if (quote == '"' && text[pos] == '\\' && pos + 1 < text.size()) {
                const char next = text[++pos];
                out.push_back(next == 'n' ? ' ' : next == 't' ? ' ' : next);
            } else {
                out.push_back(text[pos]);
            }
        }
        if (pos < text.size() && text[pos] == quote) ++pos;
        return out;
    }
    const size_t end = text.find_first_of("#\r\n", pos);
    std::string out = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    pos = end == std::string::npos ? text.size() : end;
    return out;
}

bool ReadForgeInfo(JarReader& jar, ProfileModInfo& info, std::string& icon) {
    std::string raw;
    if (!jar.Read("META-INF/neoforge.mods.toml", raw) && !jar.Read("META-INF/mods.toml", raw)) return false;

    std::string name, version, description, logo;
    int section = 0;
    size_t pos = 0;
    while (pos < raw.size()) {
        while (pos < raw.size() && (raw[pos] == ' ' || raw[pos] == '\t' || raw[pos] == '\r' || raw[pos] == '\n')) ++pos;
        if (pos >= raw.size()) break;
        if (raw[pos] == '#') {
            pos = raw.find('\n', pos);
            if (pos == std::string::npos) break;
            continue;
        }
        if (raw[pos] == '[') {
            const size_t end = raw.find('\n', pos);
            const std::string header = raw.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            if (header.rfind("[[mods]]", 0) == 0) section = section == 0 ? 1 : 2;
            else section = 2;
            pos = end == std::string::npos ? raw.size() : end;
            continue;
        }
        const size_t eq = raw.find('=', pos);
        const size_t lineEnd = raw.find('\n', pos);
        if (eq == std::string::npos || (lineEnd != std::string::npos && eq > lineEnd)) {
            pos = lineEnd == std::string::npos ? raw.size() : lineEnd;
            continue;
        }
        std::string key = raw.substr(pos, eq - pos);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        pos = eq + 1;
        const std::string value = TomlScalar(raw, pos);
        if (section == 2) continue;
        if (key == "logoFile" && logo.empty()) logo = value;
        if (section != 1) continue;
        if (key == "displayName") name = value;
        else if (key == "version") version = value;
        else if (key == "description") description = value;
    }

    if (version.find("${") != std::string::npos) {
        version.clear();
        std::string manifest;
        if (jar.Read("META-INF/MANIFEST.MF", manifest)) {
            const size_t at = manifest.find("Implementation-Version:");
            if (at != std::string::npos) {
                size_t p = at + 23;
                const size_t end = manifest.find_first_of("\r\n", p);
                version = manifest.substr(p, end == std::string::npos ? std::string::npos : end - p);
                while (!version.empty() && version.front() == ' ') version.erase(0, 1);
            }
        }
    }

    info.name = a2w(name.c_str());
    info.version = a2w(version.c_str());
    info.description = a2w(description.c_str());
    icon = logo;
    return !name.empty();
}

bool ReadLegacyForgeInfo(JarReader& jar, ProfileModInfo& info, std::string& icon) {
    std::string raw;
    if (!jar.Read("mcmod.info", raw)) return false;
    JsonArray list = ParseArray(raw);
    if (!list) {
        const JsonObject root = ParseObject(raw);
        if (root && root.HasKey(L"modList") && root.Lookup(L"modList").ValueType() == JsonValueType::Array) {
            list = root.Lookup(L"modList").GetArray();
        }
    }
    if (!list || list.Size() == 0 || list.GetAt(0).ValueType() != JsonValueType::Object) return false;
    const JsonObject mod = list.GetAt(0).GetObject();
    info.name = Field(mod, L"name");
    info.description = Field(mod, L"description");
    info.version = Field(mod, L"version");
    icon = w2a(Field(mod, L"logoFile"));
    return !info.name.empty();
}

std::wstring JarIconPath(const std::wstring& runtimeRoot, const std::string& sha1) {
    return runtimeRoot + L"\\mod-icons\\jar-" + a2w(sha1.c_str()) + L".img";
}

void ReadJar(const std::wstring& runtimeRoot, JarEntry& jar) {
    ProfileModInfo info;
    std::string icon;
    {
        JarReader reader(jar.path);
        const bool found = ReadFabricInfo(reader, info, icon) || ReadQuiltInfo(reader, info, icon) ||
            ReadForgeInfo(reader, info, icon) || ReadLegacyForgeInfo(reader, info, icon);
        if (found && !icon.empty() && !jar.sha1.empty()) {
            const std::wstring iconPath = JarIconPath(runtimeRoot, jar.sha1);
            if (GetFileAttributesW(iconPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                info.iconPath = iconPath;
            } else {
                std::string bytes;
                if (reader.Read(icon, bytes, kMaxIconBytes) && EnsureDirectoryTree(GetParentDir(iconPath))) {
                    std::ofstream out(iconPath, std::ios::binary | std::ios::trunc);
                    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                    if (out) info.iconPath = iconPath;
                }
            }
        }
    }
    info.name = Squash(info.name);
    info.description = Squash(info.description);
    info.version = Squash(info.version);
    if (info.name.empty()) {
        info.name = jar.name;
        if (info.name.size() > 4 && _wcsicmp(info.name.c_str() + info.name.size() - 4, L".jar") == 0) {
            info.name.resize(info.name.size() - 4);
        }
    }
    jar.info = info;
}

bool StatJar(const std::wstring& path, unsigned long long& size, unsigned long long& stamp) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    stamp = (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return true;
}

std::wstring CachePath(const std::wstring& runtimeRoot, const std::wstring& profileId) {
    return GetParentDir(ProfileModsDir(runtimeRoot, profileId)) + L"\\.bandit\\mod-cards.tsv";
}

std::wstring Clean(const std::wstring& value) {
    std::wstring out = value;
    for (wchar_t& ch : out) {
        if (ch == L'\t' || ch == L'\r' || ch == L'\n') ch = L' ';
    }
    return out;
}

std::vector<std::wstring> SplitTabs(const std::wstring& line) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find(L'\t', start);
        parts.push_back(line.substr(start, tab == std::wstring::npos ? std::wstring::npos : tab - start));
        if (tab == std::wstring::npos) break;
        start = tab + 1;
    }
    return parts;
}

std::map<std::wstring, JarEntry> LoadCache(const std::wstring& path) {
    std::map<std::wstring, JarEntry> out;
    std::wstring body;
    if (!ReadTextFile(path, body)) return out;
    std::wstringstream lines(body);
    std::wstring line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::vector<std::wstring> parts = SplitTabs(line);
        if (parts.size() < 11) continue;
        JarEntry entry;
        entry.name = parts[0];
        entry.size = _wcstoui64(parts[1].c_str(), nullptr, 10);
        entry.stamp = _wcstoui64(parts[2].c_str(), nullptr, 10);
        entry.sha1 = w2a(parts[3]);
        entry.published = w2a(parts[4]);
        entry.info.name = parts[5];
        entry.info.description = parts[6];
        entry.info.version = parts[7];
        entry.info.iconPath = parts[8];
        entry.info.projectId = parts[9];
        entry.info.versionId = parts[10];
        out[entry.name] = entry;
    }
    return out;
}

void SaveCache(const std::wstring& path, const std::vector<JarEntry>& jars) {
    std::wstring body;
    for (const JarEntry& jar : jars) {
        if (jar.sha1.empty()) continue;
        body += Clean(jar.name) + L"\t" + std::to_wstring(jar.size) + L"\t" + std::to_wstring(jar.stamp) + L"\t" +
            a2w(jar.sha1.c_str()) + L"\t" + a2w(jar.published.c_str()) + L"\t" +
            Clean(jar.info.name) + L"\t" + Clean(jar.info.description) + L"\t" + Clean(jar.info.version) + L"\t" +
            Clean(jar.info.iconPath) + L"\t" + Clean(jar.info.projectId) + L"\t" + Clean(jar.info.versionId) + L"\n";
    }
    EnsureDirectoryTree(GetParentDir(path));
    WriteTextFile(path, body);
}

std::string JsonList(const std::vector<std::string>& values) {
    std::string out = "[";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out += ",";
        out += "\"" + JsonEscape(values[i]) + "\"";
    }
    return out + "]";
}

JsonObject PostModrinth(const wchar_t* url, const std::string& body) {
    const HttpResult response = HttpPostString(url, body, L"application/json");
    if (!response.success()) {
        WriteLogF(L"Profile mods: %s failed HTTP %d", url, response.status);
        return nullptr;
    }
    return ParseObject(response.body);
}

void LookUpVersions(std::vector<JarEntry>& jars) {
    std::vector<std::string> hashes;
    for (const JarEntry& jar : jars) {
        if (!jar.sha1.empty()) hashes.push_back(jar.sha1);
    }
    for (size_t at = 0; at < hashes.size(); at += kModrinthBatch) {
        const std::vector<std::string> batch(hashes.begin() + at, hashes.begin() + (std::min)(hashes.size(), at + kModrinthBatch));
        const JsonObject found = PostModrinth(L"https://api.modrinth.com/v2/version_files",
            "{\"hashes\":" + JsonList(batch) + ",\"algorithm\":\"sha1\"}");
        if (!found) return;
        for (JarEntry& jar : jars) {
            const JsonObject version = ObjectField(found, a2w(jar.sha1.c_str()).c_str());
            if (!version) continue;
            jar.info.projectId = Field(version, L"project_id");
            jar.info.versionId = Field(version, L"id");
            jar.published = w2a(Field(version, L"date_published"));
            jar.channel = w2a(Field(version, L"version_type"));
            if (jar.info.version.empty()) jar.info.version = Field(version, L"version_number");
        }
    }
}

void LookUpProjects(const std::wstring& runtimeRoot, std::vector<JarEntry>& jars, unsigned generation) {
    std::vector<std::string> ids;
    std::set<std::string> seen;
    for (const JarEntry& jar : jars) {
        const std::string id = w2a(jar.info.projectId);
        if (!id.empty() && seen.insert(id).second) ids.push_back(id);
    }
    std::map<std::wstring, std::wstring> iconUrls;
    for (size_t at = 0; at < ids.size(); at += kModrinthBatch) {
        const std::vector<std::string> batch(ids.begin() + at, ids.begin() + (std::min)(ids.size(), at + kModrinthBatch));
        const std::wstring url = L"https://api.modrinth.com/v2/projects?ids=" + a2w(FormUrlEncode(JsonList(batch)).c_str());
        const HttpResult response = HttpGetString(url.c_str());
        if (!response.success()) {
            WriteLogF(L"Profile mods: project lookup failed HTTP %d", response.status);
            return;
        }
        const JsonArray projects = ParseArray(response.body);
        if (!projects) return;
        for (const IJsonValue& value : projects) {
            if (value.ValueType() != JsonValueType::Object) continue;
            const JsonObject project = value.GetObject();
            const std::wstring id = Field(project, L"id");
            const std::wstring title = Squash(Field(project, L"title"));
            const std::wstring summary = Squash(Field(project, L"description"));
            iconUrls[id] = Field(project, L"icon_url");
            for (JarEntry& jar : jars) {
                if (jar.info.projectId != id) continue;
                if (!title.empty()) jar.info.name = title;
                if (!summary.empty()) jar.info.description = summary;
            }
        }
    }

    int fetched = 0;
    for (JarEntry& jar : jars) {
        if (jar.info.projectId.empty()) continue;
        const std::wstring path = ProfileModIconPath(runtimeRoot, jar.info.projectId);
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            const std::wstring url = iconUrls[jar.info.projectId];
            if (url.empty()) continue;
            if (!StillCurrent(generation)) return;
            EnsureDirectoryTree(GetParentDir(path));
            if (!DownloadUrlToFile(url, path, nullptr)) continue;
            if (++fetched % 8 == 0) Publish(generation, jars, true);
        }
        jar.info.iconPath = path;
    }
}

std::vector<std::string> UpdateChannels(const std::string& channel) {
    if (channel == "alpha") return { "release", "beta", "alpha" };
    if (channel == "beta") return { "release", "beta" };
    return { "release" };
}

void CheckUpdates(std::vector<JarEntry>& jars, const std::string& gameVersion, const std::vector<std::string>& loaders) {
    if (gameVersion.empty() || loaders.empty()) return;
    std::map<std::string, std::vector<std::string>> byChannel;
    for (const JarEntry& jar : jars) {
        if (!jar.sha1.empty() && !jar.info.versionId.empty()) byChannel[jar.channel].push_back(jar.sha1);
    }
    for (const auto& group : byChannel) {
        const std::vector<std::string>& hashes = group.second;
        for (size_t at = 0; at < hashes.size(); at += kModrinthBatch) {
            const std::vector<std::string> batch(hashes.begin() + at, hashes.begin() + (std::min)(hashes.size(), at + kModrinthBatch));
            const JsonObject latest = PostModrinth(L"https://api.modrinth.com/v2/version_files/update",
                "{\"hashes\":" + JsonList(batch) + ",\"algorithm\":\"sha1\",\"loaders\":" + JsonList(loaders) +
                ",\"game_versions\":" + JsonList({ gameVersion }) + ",\"version_types\":" + JsonList(UpdateChannels(group.first)) + "}");
            if (!latest) return;
            for (JarEntry& jar : jars) {
                if (jar.channel != group.first) continue;
                const JsonObject version = ObjectField(latest, a2w(jar.sha1.c_str()).c_str());
                if (!version) continue;
                const std::wstring id = Field(version, L"id");
                const std::string published = w2a(Field(version, L"date_published"));
                if (id.empty() || id == jar.info.versionId) continue;
                if (!jar.published.empty() && published <= jar.published) continue;
                jar.info.updateVersionId = id;
                jar.info.updateVersionName = Squash(Field(version, L"version_number"));
            }
        }
    }
}

void RunScan(unsigned generation, std::wstring runtimeRoot, std::wstring profileId, std::string gameVersion, std::vector<std::string> loaders) {
    std::vector<JarEntry> jars;
    const std::wstring modsDir = ProfileModsDir(runtimeRoot, profileId);
    const std::wstring offDir = ProfileDisabledModsDir(runtimeRoot, profileId);
    for (const std::wstring& name : ListProfileMods(runtimeRoot, profileId)) {
        JarEntry jar;
        jar.name = name;
        jar.path = modsDir + L"\\" + name;
        jars.push_back(jar);
    }
    for (const std::wstring& name : ListProfileDisabledMods(runtimeRoot, profileId)) {
        JarEntry jar;
        jar.name = name;
        jar.path = offDir + L"\\" + name;
        jars.push_back(jar);
    }

    const std::wstring cachePath = CachePath(runtimeRoot, profileId);
    const std::map<std::wstring, JarEntry> cache = LoadCache(cachePath);
    std::vector<size_t> pending;
    for (size_t i = 0; i < jars.size(); ++i) {
        JarEntry& jar = jars[i];
        StatJar(jar.path, jar.size, jar.stamp);
        const auto hit = cache.find(jar.name);
        if (hit != cache.end() && hit->second.size == jar.size && hit->second.stamp == jar.stamp && !hit->second.sha1.empty()) {
            jar.sha1 = hit->second.sha1;
            jar.published = hit->second.published;
            jar.info = hit->second.info;
            if (!jar.info.iconPath.empty() && GetFileAttributesW(jar.info.iconPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                jar.info.iconPath.clear();
            }
        } else {
            pending.push_back(i);
        }
    }
    Publish(generation, jars, true);

    for (size_t n = 0; n < pending.size(); ++n) {
        if (!StillCurrent(generation)) return;
        JarEntry& jar = jars[pending[n]];
        Sha1File(jar.path, &jar.sha1);
        ReadJar(runtimeRoot, jar);
        if (n % 6 == 5) Publish(generation, jars, true);
    }
    Publish(generation, jars, true);
    if (!StillCurrent(generation)) return;

    LookUpVersions(jars);
    if (!StillCurrent(generation)) return;
    LookUpProjects(runtimeRoot, jars, generation);
    if (!StillCurrent(generation)) return;
    SaveCache(cachePath, jars);
    Publish(generation, jars, true);

    CheckUpdates(jars, gameVersion, loaders);
    int updates = 0;
    for (const JarEntry& jar : jars) {
        if (!jar.info.updateVersionId.empty()) ++updates;
    }
    WriteLogF(L"Profile mods: %s has %d mod(s), %d update(s)", profileId.c_str(), static_cast<int>(jars.size()), updates);
    Publish(generation, jars, false);
}

}

std::wstring ProfileModIconPath(const std::wstring& runtimeRoot, const std::wstring& projectId) {
    return runtimeRoot + L"\\mod-icons\\" + SafeFileName(projectId) + L".img";
}

void StartProfileModScan(
    const std::wstring& runtimeRoot,
    const std::wstring& profileId,
    const std::string& gameVersion,
    const std::vector<std::string>& loaders) {
    unsigned generation = 0;
    {
        std::lock_guard<std::mutex> lk(g_scan.mutex);
        generation = ++g_scan.generation;
        if (g_scan.profileId != profileId) g_scan.info.clear();
        g_scan.profileId = profileId;
        g_scan.running = true;
        g_scan.fresh = true;
    }
    std::thread([generation, runtimeRoot, profileId, gameVersion, loaders]() {
        try {
            RunScan(generation, runtimeRoot, profileId, gameVersion, loaders);
        } catch (...) {
            WriteLogF(L"Profile mods: scan of %s stopped early", profileId.c_str());
            std::lock_guard<std::mutex> lk(g_scan.mutex);
            if (g_scan.generation == generation) {
                g_scan.running = false;
                g_scan.fresh = true;
            }
        }
    }).detach();
}

void StopProfileModScan() {
    std::lock_guard<std::mutex> lk(g_scan.mutex);
    ++g_scan.generation;
    g_scan.running = false;
}

bool TakeProfileModScan(const std::wstring& profileId, ProfileModInfoMap& out, bool& running) {
    std::lock_guard<std::mutex> lk(g_scan.mutex);
    if (!g_scan.fresh || g_scan.profileId != profileId) return false;
    g_scan.fresh = false;
    out = g_scan.info;
    running = g_scan.running;
    return true;
}
