#include "offline_account.h"
#include "launcher_common.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <vector>

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

using namespace winrt::Windows::Data::Json;

namespace {

constexpr int kOfflineAccountsSchemaVersion = 1;

std::wstring OfflineAccountsJsonPath() {
    const std::wstring localState = GetLocalStateDir();
    if (localState.empty()) return {};
    return localState + L"\\offline_accounts.json";
}

std::string ToHex(const unsigned char* data, size_t len) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(hex[data[i] >> 4]);
        out.push_back(hex[data[i] & 0x0F]);
    }
    return out;
}

bool ComputeMd5(const std::string& input, unsigned char out[16]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<unsigned char> hashObject;
    ULONG objectLength = 0;
    ULONG resultLength = 0;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) != 0) {
        WriteLog(L"Offline account: MD5 provider could not be opened");
        return false;
    }
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
            sizeof(objectLength), &resultLength, 0) != 0 || objectLength == 0) {
        WriteLog(L"Offline account: MD5 object length could not be read");
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    hashObject.resize(objectLength);
    if (BCryptCreateHash(alg, &hash, hashObject.data(), objectLength, nullptr, 0, 0) != 0) {
        WriteLog(L"Offline account: MD5 hash could not be created");
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    bool ok = false;
    if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.c_str())),
            static_cast<ULONG>(input.size()), 0) != 0) {
        WriteLog(L"Offline account: MD5 hash data could not be written");
    } else if (BCryptFinishHash(hash, out, 16, 0) != 0) {
        WriteLog(L"Offline account: MD5 hash could not be finished");
    } else {
        ok = true;
    }

    BCryptDestroyHash(hash, 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

std::string JsonStringOrEmpty(const JsonObject& obj, const wchar_t* key) {
    if (!key || !obj.HasKey(key)) return {};
    try {
        if (obj.GetNamedValue(key).ValueType() != JsonValueType::String) return {};
        return w2a(std::wstring(obj.GetNamedString(key).c_str()));
    } catch (...) {
        return {};
    }
}

} // namespace

std::string GenerateOfflineUuid(const std::string& username) {
    const std::string name = "OfflinePlayer:" + username;
    unsigned char hash[16] = {};
    if (!ComputeMd5(name, hash)) return {};

    // java.util.UUID.nameUUIDFromBytes sets the version 3 bits and the IETF variant bits
    hash[6] = static_cast<unsigned char>((hash[6] & 0x0F) | 0x30);
    hash[8] = static_cast<unsigned char>((hash[8] & 0x3F) | 0x80);

    const std::string hex = ToHex(hash, 16);
    std::string uuid;
    uuid.reserve(36);
    uuid += hex.substr(0, 8) + "-";
    uuid += hex.substr(8, 4) + "-";
    uuid += hex.substr(12, 4) + "-";
    uuid += hex.substr(16, 4) + "-";
    uuid += hex.substr(20, 12);
    return uuid;
}

bool ValidateOfflineUsername(const std::string& username, std::string& error) {
    if (username.size() < 3 || username.size() > 16) {
        error = "Username must be 3-16 characters";
        return false;
    }
    for (const char c : username) {
        const bool alphaNumeric =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alphaNumeric && c != '_') {
            error = "Username may only contain letters, numbers, and underscore";
            return false;
        }
    }
    return true;
}

bool LoadOfflineAccounts(std::vector<OfflineAccount>& outAccounts, std::string& error) {
    outAccounts.clear();

    const std::wstring path = OfflineAccountsJsonPath();
    if (path.empty()) {
        error = "The launcher could not find its local storage folder";
        return false;
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // no file yet, an empty list is the correct state
        return true;
    }

    std::wstring body;
    if (!ReadTextFile(path, body)) {
        error = "Failed to read " + w2a(path);
        return false;
    }

    try {
        JsonObject root = JsonObject::Parse(winrt::hstring(body.c_str()));
        if (!root.HasKey(L"schemaVersion") ||
            root.GetNamedValue(L"schemaVersion").ValueType() != JsonValueType::Number) {
            error = "Invalid offline_accounts.json: missing schemaVersion";
            return false;
        }
        if (root.GetNamedNumber(L"schemaVersion") != kOfflineAccountsSchemaVersion) {
            error = "Unsupported offline_accounts.json schema version";
            return false;
        }
        if (!root.HasKey(L"accounts") ||
            root.GetNamedValue(L"accounts").ValueType() != JsonValueType::Array) {
            error = "Invalid offline_accounts.json: missing accounts array";
            return false;
        }

        const JsonArray arr = root.GetNamedArray(L"accounts");
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            const auto value = arr.GetAt(i);
            if (value.ValueType() != JsonValueType::Object) continue;
            const JsonObject obj = value.GetObject();

            OfflineAccount account;
            account.username = JsonStringOrEmpty(obj, L"username");
            account.uuid = JsonStringOrEmpty(obj, L"uuid");
            account.accessToken = JsonStringOrEmpty(obj, L"accessToken");
            account.userType = JsonStringOrEmpty(obj, L"userType");
            if (account.accessToken.empty()) account.accessToken = "0";
            if (account.userType.empty()) account.userType = "legacy";

            // a stored account without a valid name or uuid cannot be launched
            std::string nameError;
            if (account.username.empty() || account.uuid.empty() ||
                !ValidateOfflineUsername(account.username, nameError)) {
                WriteLogF(L"Offline account: skipping an invalid stored entry %s",
                    a2w(account.username.c_str()).c_str());
                continue;
            }
            outAccounts.push_back(account);
        }
    } catch (const winrt::hresult_error& ex) {
        error = "Offline accounts file could not be read: " + w2a(std::wstring(ex.message().c_str()));
        return false;
    }
    return true;
}

bool SaveOfflineAccounts(const std::vector<OfflineAccount>& accounts, std::string& error) {
    const std::wstring path = OfflineAccountsJsonPath();
    if (path.empty()) {
        error = "The launcher could not find its local storage folder";
        return false;
    }
    if (!EnsureDirectoryTree(GetParentDir(path))) {
        error = "Failed to create the local storage folder";
        return false;
    }

    auto jsonString = [](const std::string& value) {
        return JsonValue::CreateStringValue(winrt::hstring(a2w(value.c_str())));
    };

    JsonObject root;
    root.SetNamedValue(L"schemaVersion", JsonValue::CreateNumberValue(kOfflineAccountsSchemaVersion));

    JsonArray arr;
    for (const OfflineAccount& account : accounts) {
        JsonObject obj;
        obj.SetNamedValue(L"username", jsonString(account.username));
        obj.SetNamedValue(L"uuid", jsonString(account.uuid));
        obj.SetNamedValue(L"accessToken", jsonString(account.accessToken));
        obj.SetNamedValue(L"userType", jsonString(account.userType));
        arr.Append(obj);
    }
    root.SetNamedValue(L"accounts", arr);

    const std::wstring text = std::wstring(root.Stringify().c_str());
    if (!WriteTextFile(path, text)) {
        error = "Failed to write " + w2a(path);
        return false;
    }
    return true;
}

bool AddOfflineAccount(const std::string& username, std::string& outUuid, std::string& error) {
    if (!ValidateOfflineUsername(username, error)) return false;

    std::vector<OfflineAccount> accounts;
    if (!LoadOfflineAccounts(accounts, error)) return false;

    for (const OfflineAccount& account : accounts) {
        if (account.username == username) {
            error = "That offline profile already exists";
            return false;
        }
    }

    const std::string uuid = GenerateOfflineUuid(username);
    if (uuid.empty()) {
        error = "The offline profile id could not be generated";
        return false;
    }

    OfflineAccount account;
    account.username = username;
    account.uuid = uuid;
    account.accessToken = "0";
    account.userType = "legacy";
    accounts.push_back(account);

    if (!SaveOfflineAccounts(accounts, error)) return false;
    outUuid = uuid;
    return true;
}

bool RemoveOfflineAccount(const std::string& username, std::string& error) {
    std::vector<OfflineAccount> accounts;
    if (!LoadOfflineAccounts(accounts, error)) return false;

    const auto it = std::find_if(accounts.begin(), accounts.end(),
        [&](const OfflineAccount& account) { return account.username == username; });
    if (it == accounts.end()) {
        error = "That offline profile does not exist";
        return false;
    }
    accounts.erase(it);
    return SaveOfflineAccounts(accounts, error);
}

OfflineAccount FindOfflineAccountByUsername(const std::vector<OfflineAccount>& accounts, const std::string& username) {
    for (const OfflineAccount& account : accounts) {
        if (account.username == username) return account;
    }
    return {};
}

OfflineAccount FindOfflineAccountByUuid(const std::vector<OfflineAccount>& accounts, const std::string& uuid) {
    for (const OfflineAccount& account : accounts) {
        if (account.uuid == uuid) return account;
    }
    return {};
}

bool LoadOfflineAccount(const std::string& uuid, OfflineAccount& outAccount) {
    if (uuid.empty()) return false;

    std::vector<OfflineAccount> accounts;
    std::string error;
    if (!LoadOfflineAccounts(accounts, error)) return false;

    const OfflineAccount found = FindOfflineAccountByUuid(accounts, uuid);
    if (found.uuid.empty()) return false;
    outAccount = found;
    return true;
}

std::vector<OfflineAccount> LoadAllOfflineAccounts() {
    std::vector<OfflineAccount> accounts;
    std::string error;
    if (!LoadOfflineAccounts(accounts, error)) {
        WriteLogF(L"Offline accounts could not be loaded: %s", a2w(error.c_str()).c_str());
        accounts.clear();
    }
    return accounts;
}
