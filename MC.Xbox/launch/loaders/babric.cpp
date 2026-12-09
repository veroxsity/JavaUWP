#include "babric.h"

#include "loader_common.h"
#include "runtime_config.h"
#include "launcher_common.h"

void BabricFinalizeVersionInfo(
    MinecraftVersionInfo& info,
    const LaunchTarget& target,
    const std::wstring& packageDir,
    const LaunchTarget& defaultTarget) {
    (void)defaultTarget;

    // Babric's per-version payload is stored beside its manifest. Resolve it
    // directly from the selected target instead of inheriting a generic mods
    // directory that may point at runtime/bundled-mods or another version.
    const std::wstring targetModsDir =
        packageDir + L"\\runtime\\version-mods\\" + target.targetId;
    if (GetFileAttributesW(targetModsDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
        info.bundledModsDir = targetModsDir;
    } else {
        info.bundledModsDir.clear();
    }

    // Babric uses Fabric Loader's Knot entry point, but Beta 1.7.3 also
    // requires the separately bundled Starac compatibility bridge.
    const std::wstring packagedLoaderJar =
        packageDir + L"\\runtime\\libraries\\net\\fabricmc\\fabric-loader\\"
        + target.loaderVersion + L"\\fabric-loader-" + target.loaderVersion + L".jar";
    if (FileExistsNonEmpty(packagedLoaderJar)) {
        info.loaderJar = packagedLoaderJar;
    }

    if (info.mainClass.empty()) {
        info.mainClass = L"net.fabricmc.loader.impl.launch.knot.KnotClient";
    }
    info.extraJvmArgs.clear();
    info.extraGameArgs.clear();

    const bool beta173 = target.minecraftVersion == L"b1.7.3";
    const std::wstring staracJar = targetModsDir + L"\\starac-1.3.2+babric.jar";
    const bool staracReady = !beta173 || FileExistsNonEmpty(staracJar);

    info.supported = !info.manifestPath.empty() &&
        !info.assetIndex.empty() &&
        !info.launchVersion.empty() &&
        !info.mainClass.empty() &&
        !info.loaderJar.empty() &&
        !info.bundledModsDir.empty() &&
        staracReady;

    if (beta173 && !staracReady) {
        WriteLogF(L"Babric Beta 1.7.3 unavailable: bundled Starac bridge missing: %s", staracJar.c_str());
    }
}

void BabricAddJvmOptions(const LoaderJvmContext& ctx, std::vector<std::string>& vmOptions) {
    vmOptions.push_back("-Dfabric.log.file=" + w2a(fwd(ctx.fabricLogPath)));
    vmOptions.push_back("-Dfabric.log.level=" + std::string(VerboseLoggingEnabled() ? "debug" : "info"));
    vmOptions.push_back("-Dfabric.gameJarPath=" + w2a(fwd(ctx.clientJar)));
    vmOptions.push_back("-Dfabric.modsFolder=" + w2a(fwd(ctx.userModsDir)));

    if (DirectoryExists(ctx.bundledModsDir)) {
        vmOptions.push_back("-Dfabric.addMods=" + w2a(fwd(ctx.bundledModsDir)));
        WriteLogF(L"Babric bundled compatibility mods: %s", ctx.bundledModsDir.c_str());
    }

    if (ctx.minecraftVersion == L"b1.7.3") {
        // Starac replaces the legacy LWJGL2/AWT window path with GLFW.
        // Keep AWT headless in the UWP AppContainer; setting headless=false
        // would try to initialize a desktop toolkit that UWP does not provide.
        vmOptions.push_back("-Djava.awt.headless=true");
        vmOptions.push_back("-Dbanditvault.awt.skipAppletFrame=true");
        vmOptions.push_back("-Dorg.lwjgl.util.NoChecks=true");
        WriteLog(L"Babric Beta 1.7.3: bypassing Fabric AppletFrame; headless Applet bootstrap delegates the game window to Starac/GLFW.");
    }
}
