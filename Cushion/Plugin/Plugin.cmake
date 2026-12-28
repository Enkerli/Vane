# Cushion as a plugin: a JUCE audio effect around Source/CushionReverb.h (included by ../CMakeLists.txt when
# CUSHION_PLUGIN is on). JUCE is found the way Vane finds it: -DJUCE_PATH=..., else $JUCE_PATH, else a JUCE
# next to this repository (../../JUCE), else the macOS install, else fetched (9.0.7, as Vane's CI uses).
#
# Formats: AU, VST3 and CLAP on macOS, AUv3 on iPadOS, VST3, LV2 and CLAP on Linux, VST3 and CLAP on Windows. No standalone app,
# except on iPadOS, where an AUv3 has to live inside an app: JUCE builds that app as the Standalone (it also runs
# Cushion on the microphone's input, which is why it asks for the microphone).

# Built from Vane's own CMakeLists (VANE_BUILD_CUSHION), JUCE is already there: use it.
if(NOT COMMAND juce_add_plugin)
set(JUCE_PATH "" CACHE PATH "Path to JUCE")
if(NOT EXISTS "${JUCE_PATH}/CMakeLists.txt")
    foreach(_p "$ENV{JUCE_PATH}" "${CMAKE_CURRENT_SOURCE_DIR}/../JUCE" "${CMAKE_CURRENT_SOURCE_DIR}/../../JUCE" "/Applications/JUCE")
        if(EXISTS "${_p}/CMakeLists.txt")
            set(JUCE_PATH "${_p}" CACHE PATH "Path to JUCE" FORCE)
            break()
        endif()
    endforeach()
endif()
if(EXISTS "${JUCE_PATH}/CMakeLists.txt")
    add_subdirectory("${JUCE_PATH}" JUCE)
else()
    message(STATUS "Cushion: JUCE not found locally, fetching juce-framework/JUCE 9.0.7")
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()
endif()

option(ENKERLI_INSTALL_PLUGINS "Copy built plugins into the user plug-in folders" ON)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(_cushion_formats AUv3 Standalone)
elseif(APPLE)
    set(_cushion_formats AU VST3)
elseif(WIN32)
    set(_cushion_formats VST3)
else()
    set(_cushion_formats VST3 LV2)
endif()

juce_add_plugin(Cushion
    COMPANY_NAME                "Enkerli"
    COMPANY_WEBSITE             "https://enkerli.com"
    BUNDLE_ID                   "com.enkerli.Cushion"
    PLUGIN_MANUFACTURER_CODE    Enke
    PLUGIN_CODE                 Cush
    PRODUCT_NAME                "Cushion"
    DESCRIPTION                 "A warm room reverb for wind and voice sections"
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            TRUE    # kept for takes (CushionKeep.h); the AU stays an effect (aufx), so Logic gets no MIDI to it
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES             Fx Reverb
    AU_MAIN_TYPE                kAudioUnitType_Effect
    LV2URI                      "https://enkerli.com/plugins/cushion"
    # the icon (Assets/icon/cushion-icon.svg, rendered with music-suite's render-icon.swift): the iPadOS app and
    # its AUv3 show it; JUCE makes the platform's icon sets from these two
    ICON_BIG                    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon/cushion-1024.png"
    ICON_SMALL                  "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon/cushion-128.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT  "Cushion's own app puts the microphone's sound in the room."
    FORMATS                     ${_cushion_formats}
    COPY_PLUGIN_AFTER_BUILD     ${ENKERLI_INSTALL_PLUGINS})

target_sources(Cushion PRIVATE Plugin/CushionProcessor.cpp Plugin/CushionEditor.cpp)
target_include_directories(Cushion PRIVATE Plugin)
target_compile_definitions(Cushion PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(Cushion
    PRIVATE
        cushion_core
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ── CLAP (macOS / Linux / Windows) via clap-juce-extensions ──────────────────
# Adds a Cushion_CLAP target, installed like the others when ENKERLI_INSTALL_PLUGINS is on. Built inside Vane, Vane's
# own CLAP block has already added clap-juce-extensions; built on its own (cmake -S Cushion), it is found the same
# way: $CLAP_JUCE_PATH, a checkout next to this repository, else fetched. CLAP is not an iOS format.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    if(NOT TARGET clap_juce_extensions)
        set(CLAP_JUCE_PATH "" CACHE PATH "Path to clap-juce-extensions")
        foreach(_c "${CLAP_JUCE_PATH}" "$ENV{CLAP_JUCE_PATH}" "${CMAKE_CURRENT_SOURCE_DIR}/../../clap-juce-extensions")
            if(_c AND EXISTS "${_c}/CMakeLists.txt")
                add_subdirectory("${_c}" "${CMAKE_BINARY_DIR}/clap-juce-extensions")
                break()
            endif()
        endforeach()
        if(NOT TARGET clap_juce_extensions)
            message(STATUS "clap-juce-extensions not found locally — fetching free-audio/clap-juce-extensions")
            include(FetchContent)
            FetchContent_Declare(clap-juce-extensions
                GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
                GIT_TAG main)   # not GIT_SHALLOW: it carries the CLAP SDK as submodules
            FetchContent_MakeAvailable(clap-juce-extensions)
        endif()
    endif()
    clap_juce_extensions_plugin(TARGET Cushion
        CLAP_ID       "com.enkerli.Cushion"
        CLAP_FEATURES audio-effect reverb stereo)
endif()

# The desktop tools (no command line on iPadOS; not part of Vane's build either)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

# cushion-hostcheck: loads the built plugin as a host would and checks it (Plugin/HostCheck.cpp)
juce_add_console_app(cushion-hostcheck PRODUCT_NAME "cushion-hostcheck")
target_sources(cushion-hostcheck PRIVATE Plugin/HostCheck.cpp)
target_compile_definitions(cushion-hostcheck PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
target_link_libraries(cushion-hostcheck PRIVATE cushion_core juce::juce_audio_processors PUBLIC juce::juce_recommended_config_flags)

# cushion-snapshot: the panel drawn to a PNG (for the docs, and to look at it without a host)
juce_add_console_app(cushion-snapshot PRODUCT_NAME "cushion-snapshot")
target_sources(cushion-snapshot PRIVATE Plugin/Snapshot.cpp Plugin/CushionProcessor.cpp Plugin/CushionEditor.cpp)
target_include_directories(cushion-snapshot PRIVATE Plugin)
target_compile_definitions(cushion-snapshot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(cushion-snapshot PRIVATE cushion_core juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)

# cushion-presetcheck: the user's presets (save, recall, save over, delete), in a temporary folder (Plugin/PresetCheck.cpp)
juce_add_console_app(cushion-presetcheck PRODUCT_NAME "cushion-presetcheck")
target_sources(cushion-presetcheck PRIVATE Plugin/PresetCheck.cpp Plugin/CushionProcessor.cpp Plugin/CushionEditor.cpp)
target_include_directories(cushion-presetcheck PRIVATE Plugin)
target_compile_definitions(cushion-presetcheck PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(cushion-presetcheck PRIVATE cushion_core juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)

# cushion-keepcheck: Cushion answers another piece's Keep with its wet and dry sound, in a temporary library and take
# (Plugin/KeepCheck.cpp)
juce_add_console_app(cushion-keepcheck PRODUCT_NAME "cushion-keepcheck")
target_sources(cushion-keepcheck PRIVATE Plugin/KeepCheck.cpp Plugin/CushionProcessor.cpp Plugin/CushionEditor.cpp)
target_include_directories(cushion-keepcheck PRIVATE Plugin)
target_compile_definitions(cushion-keepcheck PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(cushion-keepcheck PRIVATE cushion_core juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
