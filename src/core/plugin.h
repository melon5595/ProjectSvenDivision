#pragma once

#include <metahook.h>
#include <string>

namespace sdiv {

extern cl_enginefunc_t g_engfuncs;
extern cl_exportfuncs_t g_exportfuncs;
extern mh_interface_t* g_pInterface;
extern metahook_api_t* g_pMetaHookAPI;
extern mh_enginesave_t* g_pMetaSave;

// Absolute path to "<gamedir>/svencoop/svendivision"
const std::string& GetAssetRootDir();

} // namespace sdiv
