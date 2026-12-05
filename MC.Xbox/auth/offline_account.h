#pragma once

#include <string>
#include <vector>

struct OfflineAccount {
    std::string username;
    std::string uuid;
    std::string accessToken = "0";
    std::string userType = "legacy";
};

bool ValidateOfflineUsername(const std::string& username, std::string& error);
std::string GenerateOfflineUuid(const std::string& username);

bool LoadOfflineAccounts(std::vector<OfflineAccount>& outAccounts, std::string& error);
bool SaveOfflineAccounts(const std::vector<OfflineAccount>& accounts, std::string& error);
bool AddOfflineAccount(const std::string& username, std::string& outUuid, std::string& error);
bool RemoveOfflineAccount(const std::string& username, std::string& error);
OfflineAccount FindOfflineAccountByUsername(const std::vector<OfflineAccount>& accounts, const std::string& username);
OfflineAccount FindOfflineAccountByUuid(const std::vector<OfflineAccount>& accounts, const std::string& uuid);

// New functions for profile integration
std::string LoadOfflineAccountId();  // Returns the UUID of the active offline account
bool LoadOfflineAccount(const std::string& uuid, OfflineAccount& outAccount);  // Load specific offline account
std::vector<OfflineAccount> LoadAllOfflineAccounts();  // Load all offline accounts for UI

