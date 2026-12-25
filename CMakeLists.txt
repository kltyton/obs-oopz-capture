cmake_minimum_required(VERSION 3.22)
project(obs-oopz-capture VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /W4 /wd4100 /wd4201 /wd4324 /EHsc)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
endif()

option(BUILD_TESTING "Build unit tests" ON)
option(BUILD_OBS_PLUGIN "Build OBS Studio plugin DLL" ON)

set(OBS_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/obs-sdk" CACHE PATH "Path to OBS SDK (include + lib)")

# ---------------------------------------------------------------------------
# Core Library (OBS-independent, testable standalone)
# ---------------------------------------------------------------------------
add_library(oopz_core STATIC
    src/config/ConfigManager.cpp
    src/core/MemberAudioHub.cpp
    src/core/DesktopSmartRouter.cpp
    src/core/MockSignalGenerator.cpp
    src/capture/DesktopOverlayWsClient.cpp
    src/capture/WasapiProcessCapture.cpp
    src/server/WsCodec.cpp
    src/server/LocalServer.cpp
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
    psapi
    shell32
)

# ---------------------------------------------------------------------------
# OBS Studio Native Plugin DLL (Pure C ABI, zero Qt ABI coupling)
# ---------------------------------------------------------------------------
if(BUILD_OBS_PLUGIN)
    set(OBS_INCLUDE_DIR "${OBS_SDK_DIR}/include")
    set(OBS_LIB "${OBS_SDK_DIR}/lib/obs.lib")
    set(OBS_FRONTEND_LIB "${OBS_SDK_DIR}/lib/obs-frontend-api.lib")

    if(NOT EXISTS "${OBS_INCLUDE_DIR}/obs-module.h" OR NOT EXISTS "${OBS_LIB}")
        message(FATAL_ERROR "OBS SDK not found in ${OBS_SDK_DIR}. Run scripts/fetch_obs_sdk.ps1 first.")
    endif()

    add_library(obs-oopz-capture MODULE
        src/plugin-main.cpp
        src/obs/OopzMemberSource.cpp
        src/obs/OopzMixSource.cpp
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
    )

    set_target_properties(obs-oopz-capture PROPERTIES
        PREFIX ""
        OUTPUT_NAME "obs-oopz-capture"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/obs-plugins/64bit"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/package/obs-plugins/64bit"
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
endif()
