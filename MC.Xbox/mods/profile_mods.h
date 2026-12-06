#pragma once

#include "mod_types.h"

#include <map>
#include <string>
#include <vector>

using ProfileModInfoMap = std::map<std::wstring, ProfileModInfo>;

std::wstring ProfileModIconPath(const std::wstring& runtimeRoot, const std::wstring& projectId);

void StartProfileModScan(
    const std::wstring& runtimeRoot,
    const std::wstring& profileId,
    const std::string& gameVersion,
    const std::vector<std::string>& loaders);

void StopProfileModScan();

bool TakeProfileModScan(const std::wstring& profileId, ProfileModInfoMap& out, bool& running);
