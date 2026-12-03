#pragma once

#include <string>
#include <vector>

#include "loader.h"

// Babric has a separate runtime contract from modern Fabric. Keep its
// legacy Beta launch requirements isolated here.
void BabricFinalizeVersionInfo(
    MinecraftVersionInfo& info,
    const LaunchTarget& target,
    const std::wstring& packageDir,
    const LaunchTarget& defaultTarget);
void BabricAddJvmOptions(const LoaderJvmContext& ctx, std::vector<std::string>& vmOptions);
