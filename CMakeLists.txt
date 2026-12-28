cmake_minimum_required(VERSION 3.24)
project(EliteTune VERSION 1.0.6 LANGUAGES CXX RC)

# ---------------------------------------------------------------------------
# EliteTune - outil de tuning logiciel pour Xbox Elite Wireless Controller S2
# Phase P0 : lecture USB/XInput, detection, affichage brut, mesure du taux
# de rapport. Aucune sortie virtuelle (ViGEm) a ce stade.
# ---------------------------------------------------------------------------

if(NOT WIN32)
    message(FATAL_ERROR "EliteTune cible uniquement Windows 10/11 (x64).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(ET_BUILD_TESTS "Compiler les tests unitaires du coeur" ON)

# --- Dependances (telechargees en archive, pas besoin de git) --------------
include(FetchContent)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.90.9.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_Declare(implot
    URL https://github.com/epezent/implot/archive/refs/tags/v0.16.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
# ViGEmClient (MIT, archive comme ViGEmBus) : compile directement, sans son CMakeLists.
FetchContent_Declare(vigemclient
    URL https://github.com/nefarius/ViGEmClient/archive/refs/heads/master.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _no_cmake)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
# FreeType (licence FTL / GPLv2, ici FTL) : rasterisation des polices avec hinting, texte net a toute echelle.
# Compile en statique, sans dependance optionnelle (zlib, png, bzip2, brotli, harfbuzz).
FetchContent_Declare(freetype
    URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(imgui implot vigemclient nlohmann_json freetype)

file(GLOB ET_VIGEM_SOURCES ${vigemclient_SOURCE_DIR}/src/*.cpp)
add_library(et_vigem STATIC ${ET_VIGEM_SOURCES})
target_include_directories(et_vigem SYSTEM PUBLIC ${vigemclient_SOURCE_DIR}/include)
target_include_directories(et_vigem PRIVATE ${vigemclient_SOURCE_DIR}/src)
target_compile_definitions(et_vigem PRIVATE WIN32_LEAN_AND_MEAN)
target_link_libraries(et_vigem PUBLIC setupapi)

add_library(et_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp
    ${implot_SOURCE_DIR}/implot.cpp
    ${implot_SOURCE_DIR}/implot_items.cpp
    ${implot_SOURCE_DIR}/implot_demo.cpp)
target_include_directories(et_imgui SYSTEM PUBLIC
    ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${implot_SOURCE_DIR})
target_compile_definitions(et_imgui PUBLIC IMGUI_DEFINE_MATH_OPERATORS IMGUI_ENABLE_FREETYPE UNICODE _UNICODE)
target_include_directories(et_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR}/misc/freetype)
target_link_libraries(et_imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi freetype)

# --- Options de compilation communes a nos cibles --------------------------
function(et_target_defaults tgt)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    endif()
    target_compile_definitions(${tgt} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(${tgt} PUBLIC ${CMAKE_SOURCE_DIR}/src)
endfunction()

# --- core : mathematiques et utilitaires purs (aucune dependance Windows) --
add_library(et_core STATIC
    src/core/report_rate.cpp
    src/core/engine.cpp
    src/core/diagnostics.cpp
    src/core/profile.cpp
    src/core/update_info.cpp)
et_target_defaults(et_core)
target_link_libraries(et_core PUBLIC nlohmann_json::nlohmann_json)  # en-tetes seulement

# --- device : abstraction materielle (XInput, SetupAPI) --------------------
add_library(et_device STATIC
    src/device/device_descriptor.cpp
    src/device/xinput_source.cpp
    src/device/pnp_scan.cpp
    src/device/battery.cpp)
et_target_defaults(et_device)
target_link_libraries(et_device PUBLIC et_core xinput setupapi)

# --- output : sortie virtuelle (ViGEm) et masquage (HidHide CLI) -----------
add_library(et_output STATIC
    src/output/vigem_x360_sink.cpp
    src/output/process_util.cpp
    src/output/hidhide_cli.cpp
    src/output/cloak_session.cpp)
et_target_defaults(et_output)
target_link_libraries(et_output PUBLIC et_device et_vigem nlohmann_json::nlohmann_json shell32 ole32 advapi32)

# --- runtime : thread temps reel, sortie, services, logs -------------------
add_library(et_runtime STATIC
    src/runtime/poller.cpp
    src/runtime/output_controller.cpp
    src/runtime/pnp_service.cpp
    src/runtime/log.cpp
    src/runtime/profile_store.cpp
    src/runtime/updater.cpp)
et_target_defaults(et_runtime)
target_link_libraries(et_runtime PUBLIC et_output avrt winmm comdlg32 winhttp bcrypt)
# Source des mises a jour : depot GitHub « compte/nom » dont les Releases publient l'installeur.
# Vide : la verification est desactivee (« aucune source configuree »).
set(ET_UPDATE_REPO "" CACHE STRING "Depot GitHub des mises a jour (compte/nom)")
target_compile_definitions(et_runtime PRIVATE ET_VERSION_STR="${PROJECT_VERSION}")

# --- garde-fou : restauration HidHide si l'app s'arrete + sonde XInput -----
add_executable(EliteTuneGuard src/guard/guard_main.cpp src/app/elitetune.rc)
et_target_defaults(EliteTuneGuard)
target_link_libraries(EliteTuneGuard PRIVATE et_output)

# --- app : interface ImGui / D3D11 -----------------------------------------
add_executable(EliteTune WIN32
    src/app/main.cpp
    src/app/theme.cpp
    src/app/widgets.cpp
    src/app/app.cpp
    src/app/elitetune.rc)
et_target_defaults(EliteTune)
target_link_libraries(EliteTune PRIVATE et_runtime et_imgui)
add_dependencies(EliteTune EliteTuneGuard)  # le garde-fou est livre a cote de l'exe
# Version unique (C++ et ressources Windows).
set(ET_VERSION_DEFS ET_VER_MAJOR=${PROJECT_VERSION_MAJOR} ET_VER_MINOR=${PROJECT_VERSION_MINOR}
    ET_VER_PATCH=${PROJECT_VERSION_PATCH} ET_VERSION_STR="${PROJECT_VERSION}")
target_compile_definitions(EliteTune PRIVATE ${ET_VERSION_DEFS} ET_UPDATE_REPO="${ET_UPDATE_REPO}")
target_compile_definitions(EliteTuneGuard PRIVATE ${ET_VERSION_DEFS} ET_FILE_NAME="EliteTuneGuard.exe"
    ET_FILE_DESC="EliteTune - garde-fou HidHide")


# --- outil de dev : fausse manette ViGEm (tests sans manette physique) ------
add_executable(EliteTuneFakePad tools/fake_pad.cpp)
et_target_defaults(EliteTuneFakePad)
target_link_libraries(EliteTuneFakePad PRIVATE et_vigem winmm)

# --- tests ------------------------------------------------------------------
if(ET_BUILD_TESTS)
    enable_testing()
    add_executable(et_core_tests tests/core_tests.cpp)
    et_target_defaults(et_core_tests)
    target_link_libraries(et_core_tests PRIVATE et_core et_output)
    add_test(NAME core COMMAND et_core_tests)
endif()
