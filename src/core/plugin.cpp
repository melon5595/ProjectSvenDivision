#include "core/plugin.h"
#include "core/cvars.h"
#include "core/hooks.h"
#include "render/ui_host.h"

#include <cstring>
#include <filesystem>

namespace sdiv {

cl_enginefunc_t g_engfuncs = {};
cl_exportfuncs_t g_exportfuncs = {};
mh_interface_t* g_pInterface = nullptr;
metahook_api_t* g_pMetaHookAPI = nullptr;
mh_enginesave_t* g_pMetaSave = nullptr;

namespace {

std::string g_assetRootDir;

void ResolveAssetRootDir() {
    char exePath[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0) {
        std::filesystem::path gameRoot = std::filesystem::path(exePath).parent_path();
        std::filesystem::path assetPath = gameRoot / "svencoop" / "svendivision";
        g_assetRootDir = assetPath.string();
    } else {
        g_assetRootDir = "svencoop/svendivision";
    }
}

} // namespace

const std::string& GetAssetRootDir() {
    if (g_assetRootDir.empty()) {
        ResolveAssetRootDir();
    }
    return g_assetRootDir;
}

} // namespace sdiv

void IPluginsV4::Init(metahook_api_t* pAPI, mh_interface_t* pInterface, mh_enginesave_t* pSave) {
    sdiv::g_pMetaHookAPI = pAPI;
    sdiv::g_pInterface = pInterface;
    sdiv::g_pMetaSave = pSave;
    sdiv::ResetLogFile();
    sdiv::Log("IPluginsV4::Init ok. Asset root: %s\n", sdiv::GetAssetRootDir().c_str());
}

void IPluginsV4::Shutdown(void) {
    sdiv::SetConsoleReady(false);
    sdiv::UiHost::Instance().Shutdown();
    sdiv::Log("IPluginsV4::Shutdown done.\n");
    sdiv::CloseLogFile();
}

void IPluginsV4::LoadEngine(cl_enginefunc_t* pEngfuncs) {
    if (pEngfuncs) {
        std::memcpy(&sdiv::g_engfuncs, pEngfuncs, sizeof(sdiv::g_engfuncs));
    }
    // Note: Do NOT call pfnRegisterVariable / pfnAddCommand / Con_Printf here;
    // the engine console & cvar systems are not ready until HUD_Init.
    sdiv::Log("IPluginsV4::LoadEngine ok.\n");
}

void IPluginsV4::LoadClient(cl_exportfuncs_t* pExportFunc) {
    if (pExportFunc) {
        std::memcpy(&sdiv::g_exportfuncs, pExportFunc, sizeof(sdiv::g_exportfuncs));
        sdiv::InstallClientExportHooks(pExportFunc);
    }
    sdiv::Log("IPluginsV4::LoadClient ok.\n");
}

void IPluginsV4::ExitGame(int iResult) {
    (void)iResult;
    sdiv::SetConsoleReady(false);
    sdiv::UiHost::Instance().Shutdown();
    sdiv::Log("IPluginsV4::ExitGame ok.\n");
}

const char* IPluginsV4::GetVersion(void) {
    return "ProjectSvenDivision 0.9.23";
}

EXPOSE_SINGLE_INTERFACE(IPluginsV4, IPluginsV4, METAHOOK_PLUGIN_API_VERSION_V4);
