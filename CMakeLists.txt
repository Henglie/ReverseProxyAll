cmake_minimum_required(VERSION 3.20)
project(ReverseProxyAll VERSION 0.1.1 LANGUAGES C CXX)

# Version single source of truth
set(RPA_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(RPA_VER_MAJOR "${PROJECT_VERSION_MAJOR}")
set(RPA_VER_MINOR "${PROJECT_VERSION_MINOR}")
set(RPA_VER_PATCH "${PROJECT_VERSION_PATCH}")
if(RPA_VER_MINOR STREQUAL "")
    set(RPA_VER_MINOR "0")
endif()
if(RPA_VER_PATCH STREQUAL "")
    set(RPA_VER_PATCH "0")
endif()
configure_file(src/app/version.h.in ${RPA_GEN_DIR}/app/version.h @ONLY)

configure_file(assets/rpa.ico ${RPA_GEN_DIR}/app/rpa.ico COPYONLY)
set(RPA_RC_FILETYPE "0x1L")
set(RPA_RC_FILE_DESC "RPA CLI")
set(RPA_RC_INTERNAL_NAME "rpa")
set(RPA_RC_ORIGINAL_FILENAME "rpa.exe")
set(RPA_RC_ICON_LINE "101 ICON \"rpa.ico\"")
configure_file(src/app/version.rc.in ${RPA_GEN_DIR}/app/version_cli.rc @ONLY)

set(RPA_RC_FILETYPE "0x2L")
set(RPA_RC_FILE_DESC "RPA In-Process Node-API Core")
set(RPA_RC_INTERNAL_NAME "rpa_core")
set(RPA_RC_ORIGINAL_FILENAME "rpa_core.node")
set(RPA_RC_ICON_LINE "")
configure_file(src/app/version.rc.in ${RPA_GEN_DIR}/app/version_node.rc @ONLY)

file(WRITE "${RPA_GEN_DIR}/version.txt" "${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8 /EHsc /W3)
    add_compile_options(
        $<$<CONFIG:Release>:/O2>
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Gw>
        $<$<CONFIG:Release>:/GL>
    )
    add_link_options(
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/LTCG>
    )
    add_compile_definitions(
        UNICODE _UNICODE
        _WIN32_WINNT=0x0A00
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
endif()

set(RPA_TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# Vendored SQLite amalgamation
add_library(sqlite3 STATIC ${RPA_TP}/sqlite/sqlite3.c)
target_include_directories(sqlite3 PUBLIC ${RPA_TP}/sqlite)
target_compile_definitions(sqlite3 PRIVATE
    SQLITE_ENABLE_FTS5
    SQLITE_ENABLE_JSON1
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
)
if(MSVC)
    target_compile_options(sqlite3 PRIVATE /w)
endif()

# Cross-platform core library (zero UI / zero Windows API / zero host types)
add_library(rpa_core STATIC
    src/core/json.cpp
    src/core/sha256.cpp
    src/core/zip_store.cpp
    src/core/mime_detect.cpp
    src/core/security_policy.cpp
    src/core/profile.cpp
    src/core/protocol.cpp
    src/core/prompt_builder.cpp
    src/core/file_packager.cpp
    src/core/response_importer.cpp
    src/core/state_store.cpp
    src/core/relay_engine.cpp
    src/core/i18n_core.cpp
)
target_include_directories(rpa_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${RPA_GEN_DIR}
)
target_link_libraries(rpa_core PUBLIC sqlite3)

# Windows platform layer (lightweight: zero WebView2, zero standalone browser engine)
if(WIN32)
    add_library(rpa_win STATIC
        src/platform/windows/win_util.cpp
        src/platform/windows/recycle.cpp
        src/platform/windows/http_server.cpp
        src/platform/windows/dir_watcher.cpp
        src/app/api_router.cpp
    )
    target_include_directories(rpa_win PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${RPA_GEN_DIR}
    )
    target_link_libraries(rpa_win PUBLIC
        rpa_core
        ws2_32
        shell32
        ole32
        oleaut32
        shlwapi
        version
        advapi32
        bcrypt
    )

    # In-process Node-API (N-API v8) native addon for DSH Desktop / Node hosts (~5-10 MB RSS, zero extra process)
    add_library(rpa_core_node MODULE
        src/napi/napi_addon.cpp
        ${RPA_GEN_DIR}/app/version_node.rc
    )
    target_include_directories(rpa_core_node PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${RPA_GEN_DIR}
        ${RPA_TP}/node_api
    )
    target_link_libraries(rpa_core_node PRIVATE rpa_win)
    set_target_properties(rpa_core_node PROPERTIES
        PREFIX ""
        OUTPUT_NAME "rpa_core"
        ARCHIVE_OUTPUT_NAME "rpa_core_node_implib"
        SUFFIX ".node"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )

    # Lightweight headless CLI / daemon fallback (~3-5 MB RSS)
    add_executable(rpa
        src/app/main_cli.cpp
        ${RPA_GEN_DIR}/app/version_cli.rc
    )
    target_link_libraries(rpa PRIVATE rpa_win)
endif()

# Automated unit, integration & security boundary tests
enable_testing()
add_executable(rpa_tests
    src/tests/test_main.cpp
)
target_include_directories(rpa_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${RPA_GEN_DIR}
)
if(WIN32)
    target_link_libraries(rpa_tests PRIVATE rpa_win)
else()
    target_link_libraries(rpa_tests PRIVATE rpa_core)
endif()
add_test(NAME rpa_all_tests COMMAND rpa_tests)
