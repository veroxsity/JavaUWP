#include "offline_account.h"
#include "launcher_common.h"
#include "runtime_config.h"

#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.h>

using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Storage;

static std::wstring OfflineAccountsJsonPath() {
    return GetLocalStateDir() + L"\\offline_accounts.json";
}

static std::string ToHex(const unsigned char* data, size_t len) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(hex[data[i] >> 4]);
        out.push_back(hex[data[i] & 0xF]);
    }
    return out;
}

static void ComputeMd5(const std::string& input, unsigned char out[16]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<unsigned char> hashObject;
    ULONG objectLength = 0;
    ULONG resultLength = 0;
    NTSTATUS status = 0;

    status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0);
    if (status != 0) {
        WriteLogF(L"BCryptOpenAlgorithmProvider failed: 0x%08X", status);
        return;
    }

    status = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength), &resultLength, 0);
    if (status != 0) {
        WriteLogF(L"BCryptGetProperty failed: 0x%08X", status);
        BCryptCloseAlgorithmProvider(alg, 0);
        return;
    }
    hashObject.resize(objectLength);

    status = BCryptCreateHash(alg, &hash, hashObject.data(), objectLength, nullptr, 0, 0);
    if (status != 0) {
        WriteLogF(L"BCryptCreateHash failed: 0x%08X", status);
        BCryptCloseAlgorithmProvider(alg, 0);
        return;
    }

    status = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.c_str())), static_cast<ULONG>(input.size()), 0);
    if (status != 0) {
        WriteLogF(L"BCryptHashData failed: 0x%08X", status);
    } else {
        status = BCryptFinishHash(hash, out, 16, 0);
        if (status != 0) {
            WriteLogF(L"BCryptFinishHash failed: 0x%08X", status);
        }
    }

    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
}

std::string GenerateOfflineUuid(const std::string& username) {
    std::string name = "OfflinePlayer:" + username;
    unsigned char hash[16] = {};
    ComputeMd5(name, hash);

    hash[6] = (hash[6] & 0x0F) | 0x30;
    hash[8] = (hash[8] & 0x3F) | 0x80;

    std::string hex = ToHex(hash, 16);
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
    for (char c : username) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
            error = "Username may only contain letters, numbers, and underscore";
            return false;
        }
    }
    return true;
}

static std::wstring OfflineAccountsDir() {
    return GetLocalStateDir();
}

bool LoadOfflineAccounts(std::vector<OfflineAccount>& outAccounts, std::string& error) {
    outAccounts.clear();
    std::wstring path = OfflineAccountsJsonPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    std::wstring body;
    if (!ReadTextFile(path, body)) {
        error = w2a(L"Failed to read " + path);
        return false;
    }

    try {
        JsonObject root = JsonObject::Parse(winrt::hstring(body.c_str()));
        if (!root.HasKey(L"accounts") || root.GetNamedValue(L"accounts").ValueType() != JsonValueType::Array) {
            error = "Invalid offline_accounts.json: missing accounts array";
            return false;
        }
        JsonArray arr = root.GetNamedArray(L"accounts");
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            auto val = arr.GetAt(i);
            if (val.ValueType() != JsonValueType::Object) continue;
            JsonObject obj = val.GetObject();
            OfflineAccount acc;
            if (obj.HasKey(L"username")) acc.username = w2a(obj.GetNamedString(L"username").c_str());
            if (obj.HasKey(L"uuid")) acc.uuid = w2a(obj.GetNamedString(L"uuid").c_str());
            if (obj.HasKey(L"accessToken")) acc.accessToken = w2a(obj.GetNamedString(L"accessToken").c_str());
            if (obj.HasKey(L"userType")) acc.userType = w2a(obj.GetNamedString(L"userType").c_str());
            if (!acc.username.empty() && !acc.uuid.empty()) {
                outAccounts.push_back(acc);
            }
        }
    } catch (const winrt::hresult_error& ex) {
        error = w2a(std::wstring(L"JSON parse failed: ") + ex.message().c_str());
        return false;
    }
    return true;
}

bool SaveOfflineAccounts(const std::vector<OfflineAccount>& accounts, std::string& error) {
    std::wstring path = OfflineAccountsJsonPath();
    if (!EnsureDirectoryTree(OfflineAccountsDir())) {
        error = w2a(L"Failed to create directory: " + OfflineAccountsDir());
        return false;
    }

    auto jsonString = [](const std::string& value) {
        return JsonValue::CreateStringValue(winrt::hstring(a2w(value.c_str())));
    };

    JsonObject root;
    root.SetNamedValue(L"schemaVersion", JsonValue::CreateNumberValue(1));
    JsonArray arr;
    for (const auto& acc : accounts) {
        JsonObject obj;
        obj.SetNamedValue(L"username", jsonString(acc.username));
        obj.SetNamedValue(L"uuid", jsonString(acc.uuid));
        obj.SetNamedValue(L"accessToken", jsonString(acc.accessToken));
        obj.SetNamedValue(L"userType", jsonString(acc.userType));
        arr.Append(obj);
    }
    root.SetNamedValue(L"accounts", arr);

    std::wstring text = std::wstring(root.Stringify().c_str());
    if (!WriteTextFile(path, text)) {
        error = w2a(L"Failed to write " + path);
        return false;
    }
    return true;
}

bool AddOfflineAccount(const std::string& username, std::string& outUuid, std::string& error) {
    std::vector<OfflineAccount> accounts;
    if (!LoadOfflineAccounts(accounts, error)) return false;

    for (const auto& acc : accounts) {
        if (acc.username == username) {
            error = "Username already exists";
            return false;
        }
    }

    outUuid = GenerateOfflineUuid(username);
    OfflineAccount newAcc;
    newAcc.username = username;
    newAcc.uuid = outUuid;
    newAcc.accessToken = "0";
    newAcc.userType = "legacy";
    accounts.push_back(newAcc);

    return SaveOfflineAccounts(accounts, error);
}

bool RemoveOfflineAccount(const std::string& username, std::string& error) {
    std::vector<OfflineAccount> accounts;
    if (!LoadOfflineAccounts(accounts, error)) return false;

    auto it = std::find_if(accounts.begin(), accounts.end(),
        [&](const OfflineAccount& a) { return a.username == username; });
    if (it == accounts.end()) {
        error = "Account not found";
        return false;
    }
    accounts.erase(it);
    return SaveOfflineAccounts(accounts, error);
}

OfflineAccount FindOfflineAccountByUsername(const std::vector<OfflineAccount>& accounts, const std::string& username) {
    for (const auto& acc : accounts) {
        if (acc.username == username) return acc;
    }
    return {};
}

OfflineAccount FindOfflineAccountByUuid(const std::vector<OfflineAccount>& accounts, const std::string& uuid) {
    for (const auto& acc : accounts) {
        if (acc.uuid == uuid) return acc;
    }
    return {};
}

// Load a specific offline account by UUID
bool LoadOfflineAccount(const std::string& uuid, OfflineAccount& outAccount) {
    std::vector<OfflineAccount> accounts;
    std::string error;
    if (!LoadOfflineAccounts(accounts, error)) return false;
    
    for (const auto& acc : accounts) {
        if (acc.uuid == uuid) {
            outAccount = acc;
            return true;
        }
    }
    return false;
}

// Load all offline accounts for UI display
std::vector<OfflineAccount> LoadAllOfflineAccounts() {
    std::vector<OfflineAccount> accounts;
    std::string error;
    LoadOfflineAccounts(accounts, error);
    return accounts;
}
