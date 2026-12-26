cmake_minimum_required(VERSION 3.22)
project(obs-oopz-capture VERSION 1.3.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Match OBS Studio's dynamic CRT (/MD) required for Qt6 Widgets integration,
# and disable VS 2022 17.10+/VS 2026 constexpr std::mutex ABI break so older
# MSVCP140.dll runtimes load and run cleanly without crashes.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

if(MSVC)
    add_compile_options(/utf-8 /W4 /wd4100 /wd4201 /wd4324 /EHsc)
    add_compile_definitions(
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
        UNICODE
        _UNICODE
        _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR
    )
endif()

option(BUILD_TESTING "Build unit tests" ON)
option(BUILD_OBS_PLUGIN "Build OBS Studio plugin DLL" ON)

set(OBS_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/obs-sdk" CACHE PATH "Path to OBS SDK (include + lib)")
set(QT6_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/qt6/6.6.3/msvc2019_64" CACHE PATH "Path to Qt6 MSVC x64 SDK")

# ---------------------------------------------------------------------------
# Core Library (OBS-independent, testable standalone)
# ---------------------------------------------------------------------------
add_library(oopz_core STATIC
    src/config/ConfigManager.cpp
    src/core/MemberAudioHub.cpp
    src/core/DesktopSmartRouter.cpp
    src/core/MockSignalGenerator.cpp
    src/capture/DesktopOverlayWsClient.cpp
    src/capture/OopzCrypto.cpp
    src/capture/OopzCloudApiClient.cpp
    src/capture/WasapiProcessCapture.cpp
    src/capture/WasapiMicCapture.cpp
    src/capture/WebAppLauncher.cpp
    src/server/WsCodec.cpp
    src/server/WebBridgeServer.cpp
    src/export/WavWriter.cpp
    src/export/FlacWriter.cpp
    src/export/SpeakerMarkerExporter.cpp
    src/export/MultiTrackRecorder.cpp
)

target_include_directories(oopz_core PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/third_party"
)

target_link_libraries(oopz_core PUBLIC
    ws2_32
    ole32
    avrt
    mmdevapi
    ksuser
    bcrypt
    crypt32
    winhttp
    psapi
    shell32
)

# ---------------------------------------------------------------------------
# OBS Studio Native Plugin DLL (Qt6 Dock UI, OBS 28-33 compatible)
# ---------------------------------------------------------------------------
if(BUILD_OBS_PLUGIN)
    set(OBS_INCLUDE_DIR "${OBS_SDK_DIR}/include")
    set(OBS_LIB "${OBS_SDK_DIR}/lib/obs.lib")
    set(OBS_FRONTEND_LIB "${OBS_SDK_DIR}/lib/obs-frontend-api.lib")

    if(NOT EXISTS "${OBS_INCLUDE_DIR}/obs-module.h" OR NOT EXISTS "${OBS_LIB}")
        message(FATAL_ERROR "OBS SDK not found in ${OBS_SDK_DIR}. Run scripts/fetch_obs_sdk.ps1 first.")
    endif()

    if(EXISTS "${QT6_SDK_DIR}/lib/cmake/Qt6")
        list(PREPEND CMAKE_PREFIX_PATH "${QT6_SDK_DIR}")
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/third_party/qt6/lib/cmake/Qt6")
        list(PREPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/qt6")
    endif()

    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

    add_library(obs-oopz-capture MODULE
        src/plugin-main.cpp
        src/obs/ObsAutoTrackSync.cpp
        src/obs/OopzMemberSource.cpp
        src/obs/OopzMixSource.cpp
        src/ui/AvatarLoader.h
        src/ui/AvatarLoader.cpp
        src/ui/MemberCardWidget.h
        src/ui/MemberCardWidget.cpp
        src/ui/OopzDockWidget.h
        src/ui/OopzDockWidget.cpp
    )

    set_target_properties(obs-oopz-capture PROPERTIES
        AUTOMOC ON
        PREFIX ""
        OUTPUT_NAME "obs-oopz-capture"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/obs-plugins/64bit"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/obs-plugins/64bit"
    )

    target_include_directories(obs-oopz-capture PRIVATE
        "${OBS_INCLUDE_DIR}"
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/third_party"
    )

    target_link_libraries(obs-oopz-capture PRIVATE
        oopz_core
        "${OBS_LIB}"
        "${OBS_FRONTEND_LIB}"
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        winhttp
    )
endif()

# ---------------------------------------------------------------------------
# Unit Tests
# ---------------------------------------------------------------------------
if(BUILD_TESTING)
    enable_testing()

    add_executable(test_ws_codec tests/test_ws_codec.cpp)
    target_link_libraries(test_ws_codec PRIVATE oopz_core)
    add_test(NAME test_ws_codec COMMAND test_ws_codec)

    add_executable(test_smart_router tests/test_smart_router.cpp)
    target_link_libraries(test_smart_router PRIVATE oopz_core)
    add_test(NAME test_smart_router COMMAND test_smart_router)

    add_executable(test_recorder_export tests/test_recorder_export.cpp)
    target_link_libraries(test_recorder_export PRIVATE oopz_core)
    add_test(NAME test_recorder_export COMMAND test_recorder_export)

    add_executable(test_member_hub tests/test_member_hub.cpp)
    target_link_libraries(test_member_hub PRIVATE oopz_core)
    add_test(NAME test_member_hub COMMAND test_member_hub)

    add_executable(test_oopz_crypto tests/test_oopz_crypto.cpp)
    target_link_libraries(test_oopz_crypto PRIVATE oopz_core)
    add_test(NAME test_oopz_crypto COMMAND test_oopz_crypto)
endif()
