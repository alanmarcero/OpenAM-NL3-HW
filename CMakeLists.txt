# OpenAM-NL3-HW: Hardware-Level Lead 3 Synthesizer Emulator (VST3 / AU / LV2 / Standalone)
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PLUGIN_VERSION LIMIT_COUNT 1)
string(STRIP "${PLUGIN_VERSION}" PLUGIN_VERSION)
project(OpenNL3 VERSION ${PLUGIN_VERSION} LANGUAGES C CXX)

if(MSVC AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zc:lambda>)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    link_libraries(atomic)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpenAMSuite)
include(CTest)

# Pure C++17 hardware emulator core (zero JUCE dependency)
set(NL3_HW_SOURCES
    src/hw/Nl3RomLoader.cpp
    src/hw/Cpu68331.cpp
    src/hw/Dsp56362.cpp
    src/hw/Dsp56362JitX64.cpp
    src/hw/Nl3Board.cpp
)
add_library(nl3_core STATIC ${NL3_HW_SOURCES})
set_target_properties(nl3_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nl3_core PUBLIC src)
if(WIN32)
    target_link_libraries(nl3_core PUBLIC avrt)
endif()
if(MSVC)
    target_compile_definitions(nl3_core PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(nl3_core PRIVATE /O2 /clang:-O3 /fp:precise /W3)
    else()
        target_compile_options(nl3_core PRIVATE /O2 /Oi /Ot /fp:precise /W3)
    endif()
else()
    target_compile_options(nl3_core PRIVATE -O3 -ffp-contract=off -Wall -Wextra)
endif()

option(OPENNL3_BUILD_TESTS "Build standalone hardware unit & ROM tests" ON)
if(OPENNL3_BUILD_TESTS)
    add_executable(nl3_tests tests/nl3_tests.cpp)
    target_link_libraries(nl3_tests PRIVATE nl3_core)
    target_compile_definitions(nl3_tests PRIVATE OPENNL3_PRESETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/presets")
    add_test(NAME nl3_tests COMMAND nl3_tests)
endif()

option(OPENNL3_BUILD_PLUGIN "Build JUCE VST3 / Standalone plugin" ON)
if(OPENNL3_BUILD_PLUGIN)
    set(OPENNL3_JUCE_DIR "" CACHE PATH "Path to local JUCE 8 checkout (empty: FetchContent from GitHub)")
    if(OPENNL3_JUCE_DIR)
        add_subdirectory(${OPENNL3_JUCE_DIR} juce)
    else()
        include(FetchContent)
        FetchContent_Declare(juce
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.9
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(juce)
    endif()

    set(OPENNL3_FORMATS VST3 Standalone)
    if(APPLE)
        list(APPEND OPENNL3_FORMATS AU)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND OPENNL3_FORMATS LV2)
    endif()

    juce_add_plugin(OpenNL3
        PRODUCT_NAME "OpenAM-NL3-HW"
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openamnl3hw"
        LV2URI "https://github.com/alanmarcero/OpenAM-NL3-HW"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Nld3
        FORMATS ${OPENNL3_FORMATS}
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
        MICROPHONE_PERMISSION_ENABLED FALSE)

    juce_add_binary_data(OpenNL3Fonts
        NAMESPACE nl3fonts
        HEADER_NAME Nl3Fonts.h
        SOURCES
            fonts/ArchivoCondensed-Bold.ttf
            fonts/ArchivoSemiCondensed-Bold.ttf
            fonts/JetBrainsMono-Medium.ttf
            fonts/Jost-Medium.ttf
            fonts/Jost-SemiBold.ttf
            fonts/Michroma-Regular.ttf)

    juce_add_binary_data(OpenNL3Presets
        NAMESPACE nl3presets
        HEADER_NAME Nl3Presets.h
        SOURCES
            presets/Alan_M_NL3_rev3.syx
            presets/Alan_M_NL2_for_NL3.syx)

    set(OPENNL3_PLUGIN_SOURCES
        src/PluginProcessor.cpp
        src/PluginEditor.cpp
        src/ui/Nl3Look.cpp
        src/ui/Nl3Panel.cpp
    )

    target_sources(OpenNL3 PRIVATE ${OPENNL3_PLUGIN_SOURCES})
    target_include_directories(OpenNL3 PRIVATE src)
    target_compile_definitions(OpenNL3 PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_REPORT_APP_USAGE=0)
    target_link_libraries(OpenNL3
        PRIVATE
            nl3_core
            OpenNL3Fonts
            OpenNL3Presets
            juce::juce_audio_utils
            juce::juce_gui_extra
        PUBLIC
            juce::juce_recommended_config_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenNL3 PRIVATE /O2 /clang:-O3)
    endif()

    openam_configure_audio_drivers(OpenNL3)
    openam_attach_low_latency_standalone(OpenNL3 "${CMAKE_CURRENT_SOURCE_DIR}/src/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenNL3 "com.alanmarcero.openamnl3hw" instrument synthesizer polyphonic stereo)
    openam_sign_macos_bundles(OpenNL3)

    option(OPENNL3_SNAPSHOT "Build OpenNL3Shot headless screenshot & verification tool" ON)
    if(OPENNL3_SNAPSHOT)
        juce_add_console_app(OpenNL3Shot PRODUCT_NAME "OpenNL3Shot")
        target_sources(OpenNL3Shot PRIVATE tools/snapshot.cpp ${OPENNL3_PLUGIN_SOURCES})
        target_include_directories(OpenNL3Shot PRIVATE src)
        target_compile_definitions(OpenNL3Shot PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISPLAY_SPLASH_SCREEN=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JucePlugin_VersionString="${PLUGIN_VERSION}"
            JUCE_MODAL_LOOPS_PERMITTED=1)
        target_link_libraries(OpenNL3Shot PRIVATE
            nl3_core
            OpenNL3Fonts
            OpenNL3Presets
            juce::juce_audio_utils
            juce::juce_gui_extra
            juce::juce_recommended_config_flags)
        if(MSVC)
            target_link_options(OpenNL3Shot PRIVATE /STACK:8388608)
        endif()
        add_test(NAME nl3_suite_checks COMMAND OpenNL3Shot --verify-ui)
    endif()

    if(OPENNL3_BUILD_TESTS)
        juce_add_console_app(nl3_ui_tests PRODUCT_NAME "nl3_ui_tests")
        target_sources(nl3_ui_tests PRIVATE tests/nl3_ui_tests.cpp ${OPENNL3_PLUGIN_SOURCES})
        target_include_directories(nl3_ui_tests PRIVATE src)
        target_compile_definitions(nl3_ui_tests PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISPLAY_SPLASH_SCREEN=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JucePlugin_VersionString="${PLUGIN_VERSION}")
        target_link_libraries(nl3_ui_tests PRIVATE
            nl3_core
            OpenNL3Fonts
            OpenNL3Presets
            juce::juce_audio_utils
            juce::juce_gui_extra
            juce::juce_recommended_config_flags)
        if(MSVC)
            target_link_options(nl3_ui_tests PRIVATE /STACK:8388608)
        endif()
        add_test(NAME nl3_ui_tests COMMAND nl3_ui_tests)
    endif()
endif()
