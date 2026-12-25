cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

# 默认静态 CRT (/MT)，尽量减少玩家端 VC++ 运行库依赖差异
# 必须在 project() 之前设置
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(ProjectSvenDivision VERSION 0.9.23 LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "ProjectSvenDivision only supports Windows (Win32 / x86).")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "ProjectSvenDivision must be configured for Win32 (x86), e.g. cmake -A Win32 ...")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# 仓库外只读参考 SDK（默认指向同级 ../reference/MetaHookSv）
# ---------------------------------------------------------------------------
set(METAHOOKSV_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../reference/MetaHookSv" CACHE PATH
    "Path to MetaHookSv reference repository")

set(METAHOOK_INCLUDE_DIR "${METAHOOKSV_DIR}/MetaHook/include")
set(METAHOOK_RENDERER_INCLUDE_DIR "${METAHOOKSV_DIR}/Plugins/Renderer/include")

if(NOT EXISTS "${METAHOOK_INCLUDE_DIR}/metahook.h")
    message(FATAL_ERROR
        "MetaHookSv headers not found at '${METAHOOK_INCLUDE_DIR}'. "
        "Clone MetaHookSv and init its MetaHook submodule, or pass -DMETAHOOKSV_DIR=<path>.")
endif()

if(NOT EXISTS "${METAHOOK_RENDERER_INCLUDE_DIR}/Interface/IMetaRenderer.h")
    message(FATAL_ERROR
        "MetaHookSv Renderer interface header not found at '${METAHOOK_RENDERER_INCLUDE_DIR}'. "
        "Initialize the Plugins/Renderer submodule in MetaHookSv.")
endif()

# ---------------------------------------------------------------------------
# 静态编译 FreeType + RmlUi 6
# ---------------------------------------------------------------------------
set(SDIV_FREETYPE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/freetype" CACHE PATH "Path to FreeType source")
set(SDIV_RMLUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/RmlUi" CACHE PATH "Path to RmlUi 6 source")

if(NOT EXISTS "${SDIV_FREETYPE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "FreeType not found at '${SDIV_FREETYPE_DIR}'. See third_party/README.md.")
endif()
if(NOT EXISTS "${SDIV_RMLUI_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "RmlUi not found at '${SDIV_RMLUI_DIR}'. See third_party/README.md.")
endif()

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(CMAKE_DISABLE_FIND_PACKAGE_Freetype ON)
add_subdirectory("${SDIV_FREETYPE_DIR}" third_party/freetype EXCLUDE_FROM_ALL)
if(NOT TARGET Freetype::Freetype)
    add_library(Freetype::Freetype ALIAS freetype)
endif()

set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_LOTTIE_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_SVG_PLUGIN OFF CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDIV_RMLUI_DIR}" third_party/RmlUi EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# SvenDivision.dll (MetaHookSv 客户端插件)
# ---------------------------------------------------------------------------
set(SDIV_SOURCES
    src/core/dllmain.cpp
    src/core/plugin.cpp
    src/core/cvars.cpp
    src/core/i18n.cpp
    src/core/hooks.cpp
    src/core/vanilla_hud.cpp
    src/data/usermsg_hook.cpp
    src/data/scoreboard_tracker.cpp
    src/data/weapon_selector.cpp
    src/data/weapon_tracker.cpp
    src/data/world_tracker.cpp
    src/data/textmsg_hook.cpp
    src/adapters/isac_router.cpp
    src/adapters/server_bridge.cpp
    src/adapters/system_ui_router.cpp
    src/render/gl_api.cpp
    src/render/perspective_motion.cpp
    src/render/rml_render_interface.cpp
    src/render/rml_system_interface.cpp
    src/render/tactical_overlay.cpp
    src/render/weapon_icon_cache.cpp
    src/render/world_hud_renderer.cpp
    src/render/world_vfx_renderer.cpp
    src/render/minimap_renderer.cpp
    src/render/config_menu.cpp
    src/render/ui_host.cpp
    "${METAHOOK_INCLUDE_DIR}/HLSDK/common/interface.cpp"
)

add_library(SvenDivision SHARED ${SDIV_SOURCES})

set_target_properties(SvenDivision PROPERTIES
    PREFIX ""
    OUTPUT_NAME "SvenDivision"
)

target_include_directories(SvenDivision PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${METAHOOK_INCLUDE_DIR}"
    "${METAHOOK_INCLUDE_DIR}/Interface"
    "${METAHOOK_INCLUDE_DIR}/HLSDK/cl_dll"
    "${METAHOOK_INCLUDE_DIR}/HLSDK/common"
    "${METAHOOK_INCLUDE_DIR}/HLSDK/engine"
    "${METAHOOK_INCLUDE_DIR}/HLSDK/pm_shared"
    "${METAHOOK_INCLUDE_DIR}/HLSDK/public"
    "${METAHOOK_INCLUDE_DIR}/VGUI"
    "${METAHOOK_INCLUDE_DIR}/SourceSDK"
    "${METAHOOK_INCLUDE_DIR}/SourceSDK/tier1"
    "${METAHOOK_RENDERER_INCLUDE_DIR}"
)

target_link_libraries(SvenDivision PRIVATE
    RmlUi::RmlUi
    Freetype::Freetype
    opengl32
)

target_compile_definitions(SvenDivision PRIVATE
    WIN32
    _WINDOWS
    _USRDLL
    _CRT_SECURE_NO_WARNINGS
    NOMINMAX
)

if(MSVC)
    target_compile_options(SvenDivision PRIVATE /W3 /utf-8 /MP /wd4996 /wd4819 /wd4828)
endif()
