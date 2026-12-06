#pragma once

#include <string>
#include <vector>

// A local, single player account. It has no Microsoft session and no entitlement,
// so the launcher only ever offers it for local play and local LAN.
struct OfflineAccount {
    std::string username;
    std::string uuid;
    std::string accessToken = "0";
    std::string userType = "legacy";
};

// 3-16 ASCII letters, digits or underscore, matching ^[A-Za-z0-9_]{3,16}$
bool ValidateOfflineUsername(const std::string& username, std::string& error);

// md5 of "OfflinePlayer:<username>" with the version 3 bits applied, the same
// value Java's UUID.nameUUIDFromBytes() produces for the same bytes.
std::string GenerateOfflineUuid(const std::string& username);

// LocalState\offline_accounts.json, versioned as { schemaVersion, accounts }.
bool LoadOfflineAccounts(std::vector<OfflineAccount>& outAccounts, std::string& error);
bool SaveOfflineAccounts(const std::vector<OfflineAccount>& accounts, std::string& error);

bool AddOfflineAccount(const std::string& username, std::string& outUuid, std::string& error);
bool RemoveOfflineAccount(const std::string& username, std::string& error);

OfflineAccount FindOfflineAccountByUsername(const std::vector<OfflineAccount>& accounts, const std::string& username);
OfflineAccount FindOfflineAccountByUuid(const std::vector<OfflineAccount>& accounts, const std::string& uuid);

// The stored id is the account uuid, which is also the id kept in Profile::offlineAccountId.
bool LoadOfflineAccount(const std::string& uuid, OfflineAccount& outAccount);
std::vector<OfflineAccount> LoadAllOfflineAccounts();
