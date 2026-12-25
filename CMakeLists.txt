cmake_minimum_required(VERSION 3.22)
project(Vane VERSION 0.2.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

# ── JUCE ─────────────────────────────────────────────────────────────────────
# Symlink JUCE alongside this directory:
#   ln -s /Users/alex/JUCE /Users/alex/Vane/JUCE
# ─────────────────────────────────────────────────────────────────────────────
find_package(JUCE CONFIG QUIET)
if(NOT JUCE_FOUND)
    set(JUCE_PATH "${CMAKE_SOURCE_DIR}/JUCE" CACHE PATH "Path to JUCE directory")
    # Probe a JUCE_PATH environment variable (one local JUCE for every repo —
    # export it once; on Linux there is no standard location) and the macOS
    # install, before falling back to fetching a private copy.
    if(NOT EXISTS "${JUCE_PATH}/CMakeLists.txt" AND EXISTS "$ENV{JUCE_PATH}/CMakeLists.txt")
        set(JUCE_PATH "$ENV{JUCE_PATH}")
    endif()
    if(NOT EXISTS "${JUCE_PATH}/CMakeLists.txt" AND EXISTS "/Applications/JUCE/CMakeLists.txt")
        set(JUCE_PATH "/Applications/JUCE")
    endif()
    if(EXISTS "${JUCE_PATH}/CMakeLists.txt")
        add_subdirectory("${JUCE_PATH}" JUCE)   # local symlink (dev machines)
    else()
        # No local JUCE (e.g. CI) — fetch it, matching the enkerli-juce archetype.
        message(STATUS "JUCE not found locally — fetching juce-framework/JUCE 9.0.7")
        include(FetchContent)
        FetchContent_Declare(JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG        9.0.7
            GIT_SHALLOW    TRUE)
        FetchContent_MakeAvailable(JUCE)
    endif()
endif()

# ── Platform ──────────────────────────────────────────────────────────────────
set(IS_IOS FALSE)
set(IS_MACOS FALSE)
set(IS_LINUX FALSE)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(IS_IOS TRUE)
    message(STATUS "Configuring for iOS / iPadOS")
elseif(APPLE)
    set(IS_MACOS TRUE)
    message(STATUS "Configuring for macOS")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(IS_LINUX TRUE)
    message(STATUS "Configuring for Linux (RPi / headless)")
endif()

if(IS_IOS)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "16.0" CACHE STRING "Minimum iOS version")
elseif(IS_MACOS)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
endif()

# ── MTS-ESP ───────────────────────────────────────────────────────────────────
# Clone libMTS into Libs/MTS-ESP:
#   cd Libs/MTS-ESP && git clone https://github.com/ODDSound/MTS-ESP .
# ─────────────────────────────────────────────────────────────────────────────
if(EXISTS "${CMAKE_SOURCE_DIR}/Libs/MTS-ESP/libMTSClient.h")
    set(VANE_HAS_MTS TRUE)
    add_library(VaneMTS STATIC Libs/MTS-ESP/libMTSClient.cpp)
    target_include_directories(VaneMTS PUBLIC Libs/MTS-ESP)
    # Linked into shared modules (CLAP/LV2 .so on Linux), so it must be PIC —
    # else ld: "relocation R_X86_64_PC32 ... can not be used making a shared object".
    set_target_properties(VaneMTS PROPERTIES POSITION_INDEPENDENT_CODE ON)
    message(STATUS "MTS-ESP found — microtuning enabled")
else()
    set(VANE_HAS_MTS FALSE)
    message(STATUS "MTS-ESP not found — equal temperament fallback (see Libs/MTS-ESP/README.md)")
endif()

# ── Plugin ────────────────────────────────────────────────────────────────────
# ── Installing built plugins ──────────────────────────────────────────────────
# Mirrors enkerli-juce/cmake/EnkerliPlugin.cmake, which Vane reimplements inline
# (it resolves JUCE independently). Desktop builds hardcoded TRUE, so
# suite-build --no-install silently did nothing here and a Vane branch build
# would still have taken over the installed plugin — the exact hazard that flag
# exists to prevent. iOS stays FALSE below regardless: a cross-compile has no
# install location on the build host.
option(ENKERLI_INSTALL_PLUGINS "Copy built plugins into the user plug-in folders" ON)

# ── Identity ──────────────────────────────────────────────────────────────────
# Who the built plugin says it is. The defaults are Vane. A variant of Vane (a fork,
# a build with extra reed models, a test build to keep beside the released one) sets
# these to install as its own plugin next to Vane instead of replacing it: its own
# name, its own AU/VST3 codes (JUCE derives the VST3 id from the manufacturer and
# plugin codes), its own bundle and CLAP ids, and its own folder for presets and
# settings. Plugin codes are four characters with at least one capital (Apple keeps
# all-lowercase codes for itself). Sessions remember a plugin by these codes, so a
# variant's sessions open in that variant only.
#   cmake -DVANE_PRODUCT_NAME="Vane Nightly" -DVANE_PLUGIN_CODE=VAnn -DVANE_FX_PLUGIN_CODE=VAnf \
#         -DVANE_BUNDLE_ID=com.example.VaneNightly ...
set(VANE_PRODUCT_NAME    "Vane"                          CACHE STRING "Plugin and app name")
set(VANE_PLUGIN_CODE     "VAne"                          CACHE STRING "AU subtype / plugin code (4 characters)")
set(VANE_BUNDLE_ID       "com.enkerli.Vane"              CACHE STRING "Bundle id (also the CLAP id)")
set(VANE_FX_PRODUCT_NAME "${VANE_PRODUCT_NAME} FX"       CACHE STRING "Name of the effect version")
set(VANE_FX_PLUGIN_CODE  "VAfx"                          CACHE STRING "Plugin code of the effect version (4 characters)")
set(VANE_FX_BUNDLE_ID    "${VANE_BUNDLE_ID}FX"           CACHE STRING "Bundle id of the effect version (also its CLAP id)")
set(VANE_DATA_FOLDER     "${VANE_PRODUCT_NAME}"          CACHE STRING
    "Folder for presets, profiles and settings (in the user's application data and Music folders)")
set(VANE_ICON_DIR        "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon" CACHE PATH
    "Folder with the icon PNGs: vane-1024.png and vane-128.png")
foreach(_vane_code VANE_PLUGIN_CODE VANE_FX_PLUGIN_CODE)
    string(LENGTH "${${_vane_code}}" _vane_len)
    if(NOT _vane_len EQUAL 4)
        message(FATAL_ERROR "${_vane_code} must be 4 characters (got \"${${_vane_code}}\")")
    endif()
endforeach()
if(VANE_PLUGIN_CODE STREQUAL VANE_FX_PLUGIN_CODE)
    message(FATAL_ERROR "VANE_PLUGIN_CODE and VANE_FX_PLUGIN_CODE must differ")
endif()
if(NOT VANE_PRODUCT_NAME STREQUAL "Vane")
    message(STATUS "Identity: ${VANE_PRODUCT_NAME} (${VANE_PLUGIN_CODE}, ${VANE_BUNDLE_ID}), "
                   "${VANE_FX_PRODUCT_NAME} (${VANE_FX_PLUGIN_CODE}, ${VANE_FX_BUNDLE_ID}), "
                   "data folder ${VANE_DATA_FOLDER}")
endif()

set(PLUGIN_BASE_PROPS
    COMPANY_NAME                "Enkerli"
    COMPANY_WEBSITE             "https://enkerli.com"
    BUNDLE_ID                   "${VANE_BUNDLE_ID}"
    PLUGIN_MANUFACTURER_CODE    Enke
    PLUGIN_CODE                 ${VANE_PLUGIN_CODE}
    PRODUCT_NAME                "${VANE_PRODUCT_NAME}"
    DESCRIPTION                 "MPE synthesizer - responds to input, shapes sound"
    IS_SYNTH                    TRUE
    NEEDS_MIDI_INPUT            TRUE
    NEEDS_MIDI_OUTPUT           TRUE    # Voice MIDI Out: notes and expression from a voice on the input
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    # The Voice input (docs/voice-input.md): Standalone reads the microphone.
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT  "${VANE_PRODUCT_NAME} follows your voice (its vowels and consonants) when the voice input is on."
    # App / plugin icon (Standalone .app, AUv3, installer).  JUCE generates the
    # platform icon sets (.icns / .ico) from these two PNGs.
    ICON_BIG                    "${VANE_ICON_DIR}/vane-1024.png"
    ICON_SMALL                  "${VANE_ICON_DIR}/vane-128.png"
    # COPY_PLUGIN_AFTER_BUILD is set per-platform below — it must be FALSE for
    # iOS cross-compiles (there is no plugin install location on the build host),
    # and follows ENKERLI_INSTALL_PLUGINS on the desktop platforms.
)

# ── Vane FX: the same plugin as an effect ─────────────────────────────────────
# A MIDI-controlled effect ("music effect" in AU terms) with its audio input on:
# insert it on an audio track (a microphone, a voice, a CV signal) and send it
# MIDI. This is how the Voice input reaches hosts that give instruments no audio
# (docs/voice-input.md). Same code and parameters as Vane, on every platform but the
# headless MODEP build (which has no use for a voice input).
# It comes with its own app ("Vane FX"), a standalone that plays from the device's
# input; on iOS that app also carries the AUv3.
if(IS_LINUX AND VANE_LINUX_HEADLESS)
    set(VANE_BUILD_FX OFF)
else()
    option(VANE_BUILD_FX "Also build Vane FX, the effect version with an audio input" ON)
endif()
set(PLUGIN_FX_PROPS
    COMPANY_NAME                "Enkerli"
    COMPANY_WEBSITE             "https://enkerli.com"
    BUNDLE_ID                   "${VANE_FX_BUNDLE_ID}"
    PLUGIN_MANUFACTURER_CODE    Enke
    PLUGIN_CODE                 ${VANE_FX_PLUGIN_CODE}
    PRODUCT_NAME                "${VANE_FX_PRODUCT_NAME}"
    DESCRIPTION                 "${VANE_PRODUCT_NAME} as an effect - a voice or signal on the input plays the synthesizer"
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            TRUE
    NEEDS_MIDI_OUTPUT           TRUE    # Voice MIDI Out: notes and expression from a voice on the input
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES             Fx Instrument
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT  "${VANE_FX_PRODUCT_NAME} follows the sound on its input (a voice, its vowels and consonants)."
    ICON_BIG                    "${VANE_ICON_DIR}/vane-1024.png"
    ICON_SMALL                  "${VANE_ICON_DIR}/vane-128.png"
)
set(VANE_PLUGIN_TARGETS Vane)
# Applies one target_* command to every plugin target (Vane, and Vane FX when built).
macro(vane_targets _cmd)
    foreach(_vane_t IN LISTS VANE_PLUGIN_TARGETS)
        cmake_language(CALL ${_cmd} ${_vane_t} ${ARGN})
    endforeach()
endmacro()

# Apple Developer Team ID — used for iOS signing.
# Override on the command line if needed: -DVANE_IOS_TEAM_ID=XXXXXXXXXX
set(VANE_IOS_TEAM_ID "P8W7XXJN6C" CACHE STRING "Apple Developer Team ID for iOS signing")

# Files shows an app's Documents folder only with both UIFileSharingEnabled (FILE_SHARING_ENABLED)
# and LSSupportsOpeningDocumentsInPlace; JUCE has an option for the first only.
# The suite's App Group: on iPad every suite app and its AUv3 share one library folder inside it
# (music-suite docs/LIBRARY_SPEC.md). The group must be registered and added to the App IDs in the
# Apple developer account. -DENKERLI_APP_GROUP= leaves it out; the library then stays in each app's sandbox.
set(ENKERLI_APP_GROUP "group.com.enkerli.mtilt" CACHE STRING "App Group the suite's iPad apps share (empty: none)")
set(VANE_IOS_APP_GROUP)
if(ENKERLI_APP_GROUP)
    set(VANE_IOS_APP_GROUP APP_GROUPS_ENABLED TRUE APP_GROUP_IDS "${ENKERLI_APP_GROUP}")
endif()

set(VANE_IOS_FILES_PLIST "<plist><dict><key>LSSupportsOpeningDocumentsInPlace</key><true/></dict></plist>")

if(IS_IOS)
    juce_add_plugin(Vane
        ${PLUGIN_BASE_PROPS}
        FORMATS                     AUv3 Standalone
        COPY_PLUGIN_AFTER_BUILD     FALSE       # cross-compiled — no local install path
        DEVELOPMENT_TEAM            "${VANE_IOS_TEAM_ID}"
        BACKGROUND_AUDIO_ENABLED    TRUE
        # Its Documents folder in Files (On My iPad › Vane): presets copied there can be imported.
        FILE_SHARING_ENABLED        TRUE
        PLIST_TO_MERGE              "${VANE_IOS_FILES_PLIST}"
        ${VANE_IOS_APP_GROUP}
        IPHONE_SCREEN_ORIENTATIONS
            UIInterfaceOrientationPortrait
            UIInterfaceOrientationPortraitUpsideDown
            UIInterfaceOrientationLandscapeLeft
            UIInterfaceOrientationLandscapeRight
        IPAD_SCREEN_ORIENTATIONS
            UIInterfaceOrientationPortrait
            UIInterfaceOrientationPortraitUpsideDown
            UIInterfaceOrientationLandscapeLeft
            UIInterfaceOrientationLandscapeRight
    )
    if(VANE_BUILD_FX)
        juce_add_plugin(VaneFX
            ${PLUGIN_FX_PROPS}
            FORMATS                     AUv3 Standalone
            COPY_PLUGIN_AFTER_BUILD     FALSE
            DEVELOPMENT_TEAM            "${VANE_IOS_TEAM_ID}"
            BACKGROUND_AUDIO_ENABLED    TRUE
            FILE_SHARING_ENABLED        TRUE
            PLIST_TO_MERGE              "${VANE_IOS_FILES_PLIST}"
            ${VANE_IOS_APP_GROUP}
            IPHONE_SCREEN_ORIENTATIONS
                UIInterfaceOrientationPortrait
                UIInterfaceOrientationPortraitUpsideDown
                UIInterfaceOrientationLandscapeLeft
                UIInterfaceOrientationLandscapeRight
            IPAD_SCREEN_ORIENTATIONS
                UIInterfaceOrientationPortrait
                UIInterfaceOrientationPortraitUpsideDown
                UIInterfaceOrientationLandscapeLeft
                UIInterfaceOrientationLandscapeRight
        )
        target_compile_definitions(VaneFX PUBLIC VANE_FX=1)
        list(APPEND VANE_PLUGIN_TARGETS VaneFX)
    endif()
elseif(IS_MACOS)
    juce_add_plugin(Vane
        ${PLUGIN_BASE_PROPS}
        FORMATS                     AU AUv3 VST3 Standalone
        COPY_PLUGIN_AFTER_BUILD     ${ENKERLI_INSTALL_PLUGINS}
        # JUCE unconditionally writes "network.client" and
        # "temporary-exception.files.all.read-write" into the AU's
        # Info.plist resourceUsage block.  Logic Pro (and GarageBand) treat
        # the broad "files.all" grant as a security violation and silently
        # refuse to load the AU — it never appears in the plug-in list.
        # Suppressing the whole block lets Logic load the AU; the resource
        # grants are meaningless for a plain AU that runs in Logic's own
        # process anyway.
        # See JUCE CMake API docs: SUPPRESS_AU_PLIST_RESOURCE_USAGE.
        SUPPRESS_AU_PLIST_RESOURCE_USAGE TRUE
    )
    if(VANE_BUILD_FX)
        juce_add_plugin(VaneFX
            ${PLUGIN_FX_PROPS}
            # No AUv3 on macOS yet: an AUv3 there takes precedence over the AU of the same identity,
            # runs sandboxed, and its web panel stays blank (docs/voice-input.md). iOS has it.
            FORMATS                     AU VST3 Standalone
            COPY_PLUGIN_AFTER_BUILD     ${ENKERLI_INSTALL_PLUGINS}
            SUPPRESS_AU_PLIST_RESOURCE_USAGE TRUE
        )
        target_compile_definitions(VaneFX PUBLIC VANE_FX=1)
        list(APPEND VANE_PLUGIN_TARGETS VaneFX)
    endif()
elseif(IS_LINUX)
    # Two Linux personalities, selected by VANE_LINUX_HEADLESS (default OFF →
    # the desktop DAW build):
    #   OFF (default) → desktop build: WebView UI (needs libwebkit2gtk dev) +
    #                   JACK, formats LV2 + VST3 + Standalone. This is the normal
    #                   Linux desktop DAW target (miniPC / Ubuntu Studio / any
    #                   distro): Ardour/Qtractor load the LV2, Reaper/Bitwig the
    #                   VST3, the Standalone patches into JACK.
    #   ON  → headless LV2 (+ Standalone), no WebView / WebKitGTK / VST3, for
    #         MODEP on PatchboxOS / Raspberry Pi specifically — MODEP renders
    #         controls from the LV2 ports and never shows a native GUI, so the
    #         WebView (and its heavy WebKitGTK dep) is dropped.
    # Build the two into separate dirs (e.g. build-linux/ and build-headless/).
    option(VANE_LINUX_HEADLESS
        "Linux: build the headless MODEP LV2 (Raspberry Pi / PatchboxOS) instead of the default desktop WebView build" OFF)
    if(VANE_LINUX_HEADLESS)
        set(_vane_linux_formats LV2 Standalone)
        set(_vane_linux_browser FALSE)
    else()
        set(_vane_linux_formats LV2 VST3 Standalone)
        # NEEDS_WEB_BROWSER makes JUCE embed its small WebKit helper executable and
        # start the WebView with fork + exec. Without it, a plug-in's WebView runs in a
        # fork of the HOST process that never execs; when the editor closes, that child
        # runs the host's exit handlers and hangs, and the host's main thread waits for
        # it forever (Bitwig: "Plug-in host is not responding", state not saved).
        set(_vane_linux_browser TRUE)
    endif()
    juce_add_plugin(Vane
        ${PLUGIN_BASE_PROPS}
        FORMATS                     ${_vane_linux_formats}
        NEEDS_WEB_BROWSER           ${_vane_linux_browser}
        LV2_URI                     "https://enkerli.com/plugins/vane"
        COPY_PLUGIN_AFTER_BUILD     ${ENKERLI_INSTALL_PLUGINS}
    )
    if(VANE_BUILD_FX)
        juce_add_plugin(VaneFX
            ${PLUGIN_FX_PROPS}
            FORMATS                     ${_vane_linux_formats}
            NEEDS_WEB_BROWSER           ${_vane_linux_browser}
            LV2_URI                     "https://enkerli.com/plugins/vane-fx"
            COPY_PLUGIN_AFTER_BUILD     ${ENKERLI_INSTALL_PLUGINS}
        )
        target_compile_definitions(VaneFX PUBLIC VANE_FX=1)
        list(APPEND VANE_PLUGIN_TARGETS VaneFX)
        # JUCE generates its WebKit helper (embedded for NEEDS_WEB_BROWSER) once per directory, as sources of a
        # library both plugins link; with Make each plugin then runs that generation, and in a parallel build the
        # two collide (BinaryData1.cpp renamed away under the other). One target makes it first, for both.
        get_directory_property(_vane_helper JUCE_EMBEDDED_LINUX_SUBPROCESS_TARGET)
        if(_vane_helper)
            get_target_property(_vane_helper_src ${_vane_helper} INTERFACE_SOURCES)
            add_custom_target(VaneLinuxHelperData DEPENDS ${_vane_helper_src})
            add_dependencies(Vane VaneLinuxHelperData)
            add_dependencies(VaneFX VaneLinuxHelperData)
        endif()
    endif()
else()
    # Windows (and any other desktop): VST3 is the plugin format there, and the
    # WebView needs the modern backend (NEEDS_WEB_BROWSER → WebView2 below).
    juce_add_plugin(Vane
        ${PLUGIN_BASE_PROPS}
        FORMATS                     VST3 Standalone
        NEEDS_WEB_BROWSER           TRUE
        NEEDS_CURL                  FALSE
        COPY_PLUGIN_AFTER_BUILD     FALSE
    )
    if(VANE_BUILD_FX)
        juce_add_plugin(VaneFX
            ${PLUGIN_FX_PROPS}
            FORMATS                     VST3 Standalone
            NEEDS_WEB_BROWSER           TRUE
            NEEDS_CURL                  FALSE
            COPY_PLUGIN_AFTER_BUILD     FALSE
        )
        target_compile_definitions(VaneFX PUBLIC VANE_FX=1)
        list(APPEND VANE_PLUGIN_TARGETS VaneFX)
    endif()
endif()

# Windows: the WebView UI needs the Edge/WebView2 backend and its SDK headers,
# which JUCE doesn't vendor. Enable the backend and fetch the NuGet (a zip) so
# every target built after this (incl. Vane_CLAP) sees <WebView2.h>.
if(WIN32)
    vane_targets(target_compile_definitions PUBLIC JUCE_USE_WIN_WEBVIEW2=1)
    include(FetchContent)
    FetchContent_Declare(webview2
        URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2792.45
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(webview2)
    include_directories("${webview2_SOURCE_DIR}/build/native/include")
endif()

# ── CLAP (macOS / Linux / Windows) via clap-juce-extensions ──────────────────
# Adds a Vane_CLAP target that shares the plugin's sources/definitions (incl. the
# Linux WebView/WebKitGTK linkage below). CLAP is not an iOS format, so skip it
# there. CLAP_ID reuses the bundle id (stable — hosts key off it). Same integration
# the suite's enkerli-juce helper uses; Vane predates that helper so it's inline.
# On Linux the default build already includes the WebView GUI (desktop); only the
# headless MODEP/Pi build (-DVANE_LINUX_HEADLESS=ON) drops it.
if(NOT IS_IOS)
    if(NOT TARGET clap_juce_extensions)
        set(CLAP_JUCE_PATH "${CMAKE_SOURCE_DIR}/clap-juce-extensions" CACHE PATH "Path to clap-juce-extensions")
        # One shared clap-juce-extensions for every repo: probe $CLAP_JUCE_PATH
        # before FetchContent, exactly as JUCE_PATH is probed above. It pulls the
        # CLAP SDK as submodules, so a private copy per repo is the slowest
        # dependency in the tree (2026-07-27).
        if(NOT EXISTS "${CLAP_JUCE_PATH}/CMakeLists.txt" AND EXISTS "$ENV{CLAP_JUCE_PATH}/CMakeLists.txt")
            set(CLAP_JUCE_PATH "$ENV{CLAP_JUCE_PATH}")
        endif()
        if(EXISTS "${CLAP_JUCE_PATH}/CMakeLists.txt")
            add_subdirectory("${CLAP_JUCE_PATH}" "${CMAKE_BINARY_DIR}/clap-juce-extensions")
        else()
            message(STATUS "clap-juce-extensions not found locally — fetching free-audio/clap-juce-extensions")
            include(FetchContent)
            FetchContent_Declare(clap-juce-extensions
                GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
                GIT_TAG main)   # not GIT_SHALLOW: it carries the CLAP SDK as submodules
            FetchContent_MakeAvailable(clap-juce-extensions)
        endif()
    endif()
    clap_juce_extensions_plugin(TARGET Vane
        CLAP_ID       "${VANE_BUNDLE_ID}"
        CLAP_FEATURES instrument synthesizer)
    if(VANE_BUILD_FX)
        clap_juce_extensions_plugin(TARGET VaneFX
            CLAP_ID       "${VANE_FX_BUNDLE_ID}"
            CLAP_FEATURES audio-effect instrument)
    endif()
endif()

add_compile_options($<$<CXX_COMPILER_ID:GNU,Clang>:-finput-charset=UTF-8>)

# ── Build timestamp ───────────────────────────────────────────────────────────
# Regenerates BuildStamp.h on every build so __DATE__/__TIME__ don't freeze
# when PluginEditor.cpp stops changing.  Uses an ALL custom target so Ninja
# always re-runs the cmake script before compiling the plugin.
set(VANE_STAMP_H "${CMAKE_CURRENT_BINARY_DIR}/BuildStamp.h")
add_custom_target(Vane_GenBuildStamp ALL
    COMMAND "${CMAKE_COMMAND}"
            "-DOUTPUT=${VANE_STAMP_H}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenBuildStamp.cmake"
    BYPRODUCTS "${VANE_STAMP_H}"
    COMMENT "Generating build timestamp → BuildStamp.h"
    VERBATIM)
vane_targets(add_dependencies Vane_GenBuildStamp)
vane_targets(target_include_directories PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# ── Sources ───────────────────────────────────────────────────────────────────
vane_targets(target_sources PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/ModMatrixEditor.cpp
    Source/PatchPanel.cpp
    Source/Synth/Oscillator.cpp
    Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp
    Source/Synth/SamplePlayer.cpp
    Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp
    Source/MPE/TuningClient.cpp
    Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp
    Source/WebUI/WebVaneEditor.cpp
    Source/Tests/ModMatrixTests.cpp
    Source/Tests/StringSafetyTests.cpp
    Source/Tests/TuningTests.cpp
    Source/Tests/TransientTests.cpp
    Source/Tests/WavetableTests.cpp
    Source/Tests/ChordTests.cpp
    Source/Tests/Cc14Tests.cpp
)

vane_targets(target_include_directories PRIVATE Source MiniSax/Source WindCore)

# ── WebUI bundle ──────────────────────────────────────────────────────────────
# The UI source (index.html) lives in the mtilt-suite monorepo (apps/vane) —
# single source shared with the standalone webapp; only the C++ editor
# (WebVaneEditor.*) stays here. Default to the maintainer's sibling checkout;
# override per machine in webui.local.cmake (gitignored) — needed here since this
# repo isn't beside mtilt-suite. The WebVaneEditor resource provider serves the
# embedded HTML to the WKWebView (no local server).
set(VANE_WEBUI_DIR "${CMAKE_SOURCE_DIR}/../mtilt-suite/apps/vane"
    CACHE PATH "Path to the Vane WebUI source (mtilt-suite/apps/vane)")
include("${CMAKE_CURRENT_SOURCE_DIR}/webui.local.cmake" OPTIONAL)
# The default above assumes mtilt-suite is a SIBLING checkout. Before failing,
# probe the other supported layouts: this repo nested INSIDE the monorepo
# (…/mtilt-suite/Vane), a sibling still named music-suite (the folder's
# name before the rename), and an MTILT_SUITE or MUSIC_SUITE environment variable
# pointing at the monorepo checkout. webui.local.cmake still wins when present.
if(NOT EXISTS "${VANE_WEBUI_DIR}/index.html")
    foreach(_webui_cand "${CMAKE_SOURCE_DIR}/../apps/vane" "${CMAKE_SOURCE_DIR}/../music-suite/apps/vane"
            "$ENV{MTILT_SUITE}/apps/vane" "$ENV{MUSIC_SUITE}/apps/vane")
        if(EXISTS "${_webui_cand}/index.html")
            set(VANE_WEBUI_DIR "${_webui_cand}" CACHE PATH
                "Path to the Vane WebUI source (mtilt-suite/apps/vane)" FORCE)
            message(STATUS "Vane WebUI: found at ${_webui_cand}")
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${VANE_WEBUI_DIR}/index.html")
    message(FATAL_ERROR
        "Vane WebUI source not found at ${VANE_WEBUI_DIR}. It now lives in the "
        "mtilt-suite monorepo (apps/vane). Check out mtilt-suite (or a folder still named music-suite) next to this repo, "
        "set VANE_WEBUI_DIR in webui.local.cmake, or export MTILT_SUITE=/path/to/the/checkout.")
endif()
# Clair (Source/Synth/ClairPack.h): the suite's Clair EP voice, header only, from the same mtilt-suite
# checkout as the page (packages/clair/cpp/Clair.hpp), so Vane plays the one copy the suite keeps.
get_filename_component(VANE_CLAIR_DIR "${VANE_WEBUI_DIR}/../../packages/clair/cpp" ABSOLUTE)
if(NOT EXISTS "${VANE_CLAIR_DIR}/Clair.hpp")
    message(FATAL_ERROR
        "Clair.hpp not found at ${VANE_CLAIR_DIR}: Vane takes its Clair engine from the mtilt-suite checkout "
        "that holds its page (packages/clair/cpp). Update that checkout (Clair came into mtilt-suite on 2026-12-22).")
endif()
vane_targets(target_include_directories PRIVATE "${VANE_CLAIR_DIR}")
include_directories("${VANE_CLAIR_DIR}")   # the tools and self test below compile the processor too
# Menagerie (Source/Synth/MenageriePack.h): the suite's other synth engines, header only, from the same checkout
# (packages/menagerie/cpp/Menagerie.hpp).
get_filename_component(VANE_MENAGERIE_DIR "${VANE_WEBUI_DIR}/../../packages/menagerie/cpp" ABSOLUTE)
if(NOT EXISTS "${VANE_MENAGERIE_DIR}/Menagerie.hpp")
    message(FATAL_ERROR
        "Menagerie.hpp not found at ${VANE_MENAGERIE_DIR}: Vane takes its Menagerie engines from the mtilt-suite "
        "checkout that holds its page (packages/menagerie/cpp). Update that checkout.")
endif()
vane_targets(target_include_directories PRIVATE "${VANE_MENAGERIE_DIR}")
include_directories("${VANE_MENAGERIE_DIR}")

juce_add_binary_data(VaneWebUI
    HEADER_NAME BinaryDataWebUI.h
    NAMESPACE   BinaryData
    SOURCES     "${VANE_WEBUI_DIR}/index.html")
vane_targets(target_link_libraries PRIVATE VaneWebUI)

# ── Factory wavetable library (bundled, CC0 / Public Domain) ─────────────────
# A curated subset compiled into BinaryData so the browser works on AUv3/iOS
# without any file picker.  library.json is the manifest; .wav files are the
# tables.  Re-run Assets/library/build_manifest.py to regenerate the manifest.
juce_add_binary_data(VaneLibrary
    HEADER_NAME BinaryDataLibrary.h
    NAMESPACE   BinaryDataLib
    SOURCES
        Assets/library/library.json
        Assets/library/AKWF_violin.wav
        Assets/library/AKWF_oboe.wav
        Assets/library/AKWF_pluckalgo.wav
        Assets/library/AKWF_stringbox.wav
        Assets/library/AKWF_bw_perfectwaves.wav)
vane_targets(target_link_libraries PRIVATE VaneLibrary)

# ── Factory transient samples (PCM attacks / breath chiffs) ──────────────────
# All samples are CC0-1.0 (Versilian Studios VSCO-2-CE and VCSL).
# Trimmed to attack-onset only (280–380 ms), mono, 16-bit PCM.
# Sources:
#   Flute, Clarinet, Cello, Trumpet: github.com/sgossner/VSCO-2-CE
#   Recorder:                        github.com/sgossner/VCSL
juce_add_binary_data(VaneTransients
    HEADER_NAME BinaryDataTransients.h
    NAMESPACE   BinaryDataTrn
    SOURCES
        Assets/transients/flute_stac_A4.wav
        Assets/transients/recorder_stac_D4.wav
        Assets/transients/clarinet_stac_D4.wav
        Assets/transients/cello_spic_C3.wav
        Assets/transients/trumpet_stac_A4.wav
        Assets/transients/gen_tongue.wav
        Assets/transients/gen_click.wav
        Assets/transients/gen_chiff.wav
        Assets/transients/gen_knock.wav
        Assets/transients/gen_pick.wav
        Assets/transients/gen_buzz.wav
        Assets/transients/gen_ping.wav
        Assets/transients/gen_squeak.wav
        Assets/transients/gen_scratch.wav
        Assets/transients/gen_tick.wav)
vane_targets(target_link_libraries PRIVATE VaneTransients)

# On Linux, the opt-in headless MODEP/Pi build (-DVANE_LINUX_HEADLESS=ON) drops
# the WebView UI: MODEP renders plugin controls from the LV2 ports and never
# shows a plugin's native GUI, so the WebView is unnecessary — and dropping it
# removes the heavy WebKitGTK + GTK3 build dependency. The default desktop build
# keeps the WebView (and builds VST3).
if(IS_LINUX AND VANE_LINUX_HEADLESS)
    vane_targets(target_compile_definitions PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
    message(STATUS "Linux build is HEADLESS (MODEP/Pi: no WebView UI, no WebKitGTK, no VST3)")
else()
    vane_targets(target_compile_definitions PUBLIC JUCE_WEB_BROWSER=1)   # WKWebView on Apple / WebKitGTK on Linux
    if(IS_LINUX)
        # Desktop/VNC standalone: WebView UI (needs libwebkit2gtk-*-dev) + JACK
        # so Vane shows up as a JACK client you can patch in the Patchbox graph.
        vane_targets(target_compile_definitions PUBLIC JUCE_JACK=1)
        message(STATUS "Linux build uses WebView UI + JACK (needs libwebkit2gtk + JACK)")
        # juce_gui_extra's WebBrowserComponent includes <gtk/gtk.h> + WebKitGTK,
        # but JUCE's module CMake doesn't always propagate their include dirs to
        # the consuming target — add them explicitly (try 4.1, fall back to 4.0).
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(VANE_WEBKIT QUIET IMPORTED_TARGET webkit2gtk-4.1 gtk+-x11-3.0)
        if(NOT VANE_WEBKIT_FOUND)
            pkg_check_modules(VANE_WEBKIT REQUIRED IMPORTED_TARGET webkit2gtk-4.0 gtk+-x11-3.0)
        endif()
        vane_targets(target_link_libraries PRIVATE PkgConfig::VANE_WEBKIT)
    endif()
endif()
if(IS_IOS AND ENKERLI_APP_GROUP)
    vane_targets(target_compile_definitions PUBLIC ENKERLI_APP_GROUP="${ENKERLI_APP_GROUP}")
endif()
# The suite's iCloud folder (music-suite docs/LIBRARY_SPEC.md §8): the iPad app (not its AUv3)
# keeps the library in step with it, so the Mac and the iPad share one library. The container must
# be registered in the Apple developer account (Identifiers, iCloud Containers).
# -DENKERLI_ICLOUD_CONTAINER= leaves it out. cmake/SuiteICloud.cmake is a copy of enkerli-juce's.
include(cmake/SuiteICloud.cmake)
if(IS_IOS)
    vane_targets(target_sources PRIVATE Source/SuiteLibraryCloud.mm)
    set_source_files_properties(Source/SuiteLibraryCloud.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
if(IS_IOS AND ENKERLI_ICLOUD_CONTAINER)
    vane_targets(target_compile_definitions PUBLIC ENKERLI_ICLOUD_CONTAINER="${ENKERLI_ICLOUD_CONTAINER}")
    foreach(_vane_t IN LISTS VANE_PLUGIN_TARGETS)
        enkerli_suite_icloud_app(${_vane_t}_Standalone)
    endforeach()
endif()
vane_targets(target_compile_definitions PUBLIC
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

if(VANE_HAS_MTS)
    vane_targets(target_compile_definitions PUBLIC VANE_HAS_MTS=1)
    vane_targets(target_link_libraries PRIVATE VaneMTS)
endif()

vane_targets(target_link_libraries PRIVATE
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_plugin_client
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_core
    juce::juce_data_structures
    juce::juce_dsp
    juce::juce_events
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
# LTO is fragile on a 4 GB Pi (link can OOM); enable it only off-device.
if(NOT IS_LINUX)
    vane_targets(target_link_libraries PRIVATE juce::juce_recommended_lto_flags)
endif()

# ── Offline render probe (headless diagnostics) ───────────────────────────────
# Instantiates VaneProcessor and renders audio with no GUI, so engine behaviour
# can be measured without a host.  Reuses the plugin's own source files.
juce_add_console_app(VaneRenderProbe PRODUCT_NAME VaneRenderProbe)
set_target_properties(VaneRenderProbe PROPERTIES EXCLUDE_FROM_ALL TRUE)  # build on demand only
target_sources(VaneRenderProbe PRIVATE
    Tools/RenderProbe/main.cpp
    Source/PluginProcessor.cpp
    Source/Synth/Oscillator.cpp
    Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp
    Source/Synth/SamplePlayer.cpp
    Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp
    Source/MPE/TuningClient.cpp
    Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp
    Source/WebUI/WebVaneEditor.cpp
    Source/Tests/ModMatrixTests.cpp
    Source/Tests/StringSafetyTests.cpp
    Source/Tests/TuningTests.cpp
    Source/Tests/TransientTests.cpp
    Source/Tests/WavetableTests.cpp
    Source/Tests/ChordTests.cpp
    Source/Tests/Cc14Tests.cpp
)
target_include_directories(VaneRenderProbe PRIVATE Source MiniSax/Source WindCore "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(VaneRenderProbe PUBLIC
    JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="Vane")
# Headless on Linux, mirroring the main plugin and VanePresetExport: the raw
# JUCE_WEB_BROWSER=1 define misses JUCE's WebKitGTK pkg-config plumbing there.
if(IS_LINUX)
    target_compile_definitions(VaneRenderProbe PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
else()
    target_compile_definitions(VaneRenderProbe PUBLIC JUCE_WEB_BROWSER=1)
endif()
add_dependencies(VaneRenderProbe Vane_GenBuildStamp)
if(VANE_HAS_MTS)
    target_compile_definitions(VaneRenderProbe PUBLIC VANE_HAS_MTS=1)
    target_link_libraries(VaneRenderProbe PRIVATE VaneMTS)
endif()
target_link_libraries(VaneRenderProbe PRIVATE
    VaneWebUI VaneLibrary VaneTransients
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_data_structures juce::juce_dsp juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# ── Performance renderer (plays a MIDI or text performance through the processor, on demand) ──
# VanePerfRender perf.mid|perf.txt out.wav [sampleRate] [seconds]; VANE_SET / VANE_STATE as in its source.
juce_add_console_app(VanePerfRender PRODUCT_NAME VanePerfRender)
set_target_properties(VanePerfRender PROPERTIES EXCLUDE_FROM_ALL TRUE)  # build on demand only
target_sources(VanePerfRender PRIVATE
    Tools/PerfRender/main.cpp
    Source/PluginProcessor.cpp
    Source/Synth/Oscillator.cpp
    Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp
    Source/Synth/SamplePlayer.cpp
    Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp
    Source/MPE/TuningClient.cpp
    Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp
    Source/WebUI/WebVaneEditor.cpp
    Source/Tests/ModMatrixTests.cpp
    Source/Tests/StringSafetyTests.cpp
    Source/Tests/TuningTests.cpp
    Source/Tests/TransientTests.cpp
    Source/Tests/WavetableTests.cpp
    Source/Tests/ChordTests.cpp
    Source/Tests/Cc14Tests.cpp
)
target_include_directories(VanePerfRender PRIVATE Source MiniSax/Source WindCore "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(VanePerfRender PUBLIC
    JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="Vane")
# Headless on Linux, mirroring the main plugin and VanePresetExport: the raw
# JUCE_WEB_BROWSER=1 define misses JUCE's WebKitGTK pkg-config plumbing there.
if(IS_LINUX)
    target_compile_definitions(VanePerfRender PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
else()
    target_compile_definitions(VanePerfRender PUBLIC JUCE_WEB_BROWSER=1)
endif()
add_dependencies(VanePerfRender Vane_GenBuildStamp)
if(VANE_HAS_MTS)
    target_compile_definitions(VanePerfRender PUBLIC VANE_HAS_MTS=1)
    target_link_libraries(VanePerfRender PRIVATE VaneMTS)
endif()
target_link_libraries(VanePerfRender PRIVATE
    VaneWebUI VaneLibrary VaneTransients
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_data_structures juce::juce_dsp juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# ── Preset generator (writes the playing-test presets, on demand) ─────────────
juce_add_console_app(VanePresetGen PRODUCT_NAME VanePresetGen)
set_target_properties(VanePresetGen PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(VanePresetGen PRIVATE
    Tools/PresetGen/main.cpp
    Source/PluginProcessor.cpp Source/Synth/Oscillator.cpp Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp Source/Synth/SamplePlayer.cpp Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp Source/MPE/TuningClient.cpp Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp Source/WebUI/WebVaneEditor.cpp
    Source/Tests/ModMatrixTests.cpp Source/Tests/StringSafetyTests.cpp Source/Tests/TuningTests.cpp
    Source/Tests/TransientTests.cpp Source/Tests/WavetableTests.cpp Source/Tests/ChordTests.cpp)
target_include_directories(VanePresetGen PRIVATE Source MiniSax/Source WindCore "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(VanePresetGen PUBLIC
    JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="Vane")
if(IS_LINUX)   # headless on Linux (see VaneRenderProbe note)
    target_compile_definitions(VanePresetGen PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
else()
    target_compile_definitions(VanePresetGen PUBLIC JUCE_WEB_BROWSER=1)
endif()
add_dependencies(VanePresetGen Vane_GenBuildStamp)
if(VANE_HAS_MTS)
    target_compile_definitions(VanePresetGen PUBLIC VANE_HAS_MTS=1)
    target_link_libraries(VanePresetGen PRIVATE VaneMTS)
endif()
target_link_libraries(VanePresetGen PRIVATE
    VaneWebUI VaneLibrary VaneTransients
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_data_structures juce::juce_dsp juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# ── Preset exporter (→ MODEP-style LV2 preset bundles, on demand) ─────────────
# Converts every *.vanepreset into a /var/modep/lv2-presets/Vane-<name>.lv2 bundle
# by running the real getStateInformation() → base64.  Built headless on Linux so
# it pulls in no WebKitGTK (mirrors the main plugin's VANE_HEADLESS path).
juce_add_console_app(VanePresetExport PRODUCT_NAME VanePresetExport)
set_target_properties(VanePresetExport PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(VanePresetExport PRIVATE
    Tools/PresetExport/main.cpp
    Source/PluginProcessor.cpp Source/Synth/Oscillator.cpp Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp Source/Synth/SamplePlayer.cpp Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp Source/MPE/TuningClient.cpp Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp Source/WebUI/WebVaneEditor.cpp)
target_include_directories(VanePresetExport PRIVATE Source MiniSax/Source WindCore "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(VanePresetExport PUBLIC
    JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="Vane")
if(IS_LINUX)
    target_compile_definitions(VanePresetExport PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
else()
    target_compile_definitions(VanePresetExport PUBLIC JUCE_WEB_BROWSER=1)
endif()
add_dependencies(VanePresetExport Vane_GenBuildStamp)
if(VANE_HAS_MTS)
    target_compile_definitions(VanePresetExport PUBLIC VANE_HAS_MTS=1)
    target_link_libraries(VanePresetExport PRIVATE VaneMTS)
endif()
target_link_libraries(VanePresetExport PRIVATE
    VaneWebUI VaneLibrary VaneTransients
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_data_structures juce::juce_dsp juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# ── VaneSelfTest ──────────────────────────────────────────────────────────────
# Authoritative headless unit-test gate.  Mirrors VanePresetGen's source/link set
# (so the in-tree tests + their deps compile in directly and are not dead-stripped
# as they are from the plugin's shared-code lib) but its main() runs UnitTestRunner
# and returns exit code == failure count.  Build + run on demand:
#   cmake --build build-mac --target VaneSelfTest && \
#     ./build-mac/VaneSelfTest_artefacts/<cfg>/VaneSelfTest ; echo $?
juce_add_console_app(VaneSelfTest PRODUCT_NAME VaneSelfTest)
set_target_properties(VaneSelfTest PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(VaneSelfTest PRIVATE
    Tools/SelfTest/main.cpp
    Source/PluginProcessor.cpp Source/Synth/Oscillator.cpp Source/Synth/Wavetable.cpp
    Source/Synth/SynthVoice.cpp MiniSax/Source/MiniSaxVoice.cpp Source/Synth/SamplePlayer.cpp Source/Synth/TransientLibrary.cpp
    Source/Modulation/ModMatrix.cpp Source/MPE/TuningClient.cpp Source/Preset/PresetManager.cpp Source/Preset/ChordConfigStore.cpp
    Source/Profile/ProfileManager.cpp Source/WebUI/WebVaneEditor.cpp
    Source/Tests/ModMatrixTests.cpp Source/Tests/StringSafetyTests.cpp Source/Tests/TuningTests.cpp
    Source/Tests/TransientTests.cpp Source/Tests/WavetableTests.cpp Source/Tests/ChordTests.cpp
    Source/Tests/Cc14Tests.cpp Source/Tests/ReedModelTests.cpp Source/Tests/TakeKeeperTests.cpp Source/Tests/PresetFactsTests.cpp Source/Tests/HostSetupTests.cpp Source/Tests/ClairTests.cpp Source/Tests/MenagerieTests.cpp)
target_include_directories(VaneSelfTest PRIVATE Source MiniSax/Source WindCore "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(VaneSelfTest PUBLIC
    JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="Vane")
if(IS_LINUX)   # headless on Linux (see VaneRenderProbe note)
    target_compile_definitions(VaneSelfTest PUBLIC JUCE_WEB_BROWSER=0 VANE_HEADLESS=1)
else()
    target_compile_definitions(VaneSelfTest PUBLIC JUCE_WEB_BROWSER=1)
endif()
add_dependencies(VaneSelfTest Vane_GenBuildStamp)
if(VANE_HAS_MTS)
    target_compile_definitions(VaneSelfTest PUBLIC VANE_HAS_MTS=1)
    target_link_libraries(VaneSelfTest PRIVATE VaneMTS)
endif()
target_link_libraries(VaneSelfTest PRIVATE
    VaneWebUI VaneLibrary VaneTransients
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_data_structures juce::juce_dsp juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# ── Factory presets (optional) ───────────────────────────────────────────────
#   cmake -B build -DVANE_FACTORY_PRESETS_DIR=/path/to/folder
#   cmake -B build "-DVANE_FACTORY_PRESETS_DIR=Assets/presets/Clair;Assets/presets/Diosynth"
# Every .vanepreset in the folder (or folders: a CMake list; a relative path is from this
# repository) is compiled in and written into the presets folder
# the first time the plug-in or the app starts without it: on iPad, where the AUv3 and
# the app each have their own folder and nothing can be copied there, it is how a build
# comes with presets. A preset already there is kept (it may have been edited); one
# deleted comes back at the next start. Without the option there are none. CI builds
# pass Assets/presets/Clair (.github/workflows/ci.yml).
set(VANE_FACTORY_PRESETS_DIR "" CACHE STRING "Folder(s) of .vanepreset files compiled in as factory presets; empty = none")
if(VANE_FACTORY_PRESETS_DIR)
    set(_vane_factory_presets "")
    foreach(_dir IN LISTS VANE_FACTORY_PRESETS_DIR)
        get_filename_component(_dir "${_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        file(GLOB _found CONFIGURE_DEPENDS "${_dir}/*.vanepreset")
        if(NOT _found)
            message(FATAL_ERROR "VANE_FACTORY_PRESETS_DIR: ${_dir} has no .vanepreset files")
        endif()
        list(APPEND _vane_factory_presets ${_found})
    endforeach()
    list(LENGTH _vane_factory_presets _n)
    message(STATUS "Vane: ${_n} factory presets from ${VANE_FACTORY_PRESETS_DIR}")
    juce_add_binary_data(VaneFactoryPresets HEADER_NAME BinaryDataPresets.h NAMESPACE BinaryDataPresets
        SOURCES ${_vane_factory_presets})
    foreach(_t ${VANE_PLUGIN_TARGETS})
        if(TARGET ${_t})
            target_link_libraries(${_t} PRIVATE VaneFactoryPresets)
            target_compile_definitions(${_t} PRIVATE VANE_HAS_FACTORY_PRESETS=1)
        endif()
    endforeach()
endif()

# ── Extra reed models (Source/Synth/ReedModelPack.h) ──────────────────────────
# A build can add reed models of its own after MiniSax and WindCore:
#   cmake -B build -DVANE_EXTRA_MODELS_DIR=/path/to/folder
# The folder's CMakeLists.txt defines an INTERFACE library named vane_extra_models whose
# sources register a pack (vane::reedpack::Registrar); it is linked into every target
# that builds the processor, so its registration is always compiled in. A panel.js in
# the folder is run in the panel before the page's own scripts (it may set
# window.VANE_MODEL_INFO, VANE_CHOICE, VANE_CTL and VANE_EXTRA; see apps/vane/index.html).
# An INTERFACE library vane_extra_models_tests, if the folder defines one, goes into VaneSelfTest.
# Without the option Vane has only its own models, and nothing here is built.
set(VANE_EXTRA_MODELS_DIR "" CACHE PATH "Folder with extra reed models (a CMakeLists.txt defining vane_extra_models); empty = none")
if(VANE_EXTRA_MODELS_DIR)
    if(NOT EXISTS "${VANE_EXTRA_MODELS_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "VANE_EXTRA_MODELS_DIR=${VANE_EXTRA_MODELS_DIR} has no CMakeLists.txt")
    endif()
    message(STATUS "Vane: extra reed models from ${VANE_EXTRA_MODELS_DIR}")
    add_subdirectory("${VANE_EXTRA_MODELS_DIR}" "${CMAKE_BINARY_DIR}/vane-extra-models")
    set(_vane_extra_panel FALSE)
    if(EXISTS "${VANE_EXTRA_MODELS_DIR}/panel.js")
        juce_add_binary_data(VaneExtraPanel HEADER_NAME BinaryDataExtraPanel.h NAMESPACE ExtraPanel
            SOURCES "${VANE_EXTRA_MODELS_DIR}/panel.js")
        set(_vane_extra_panel TRUE)
    endif()
    foreach(_t ${VANE_PLUGIN_TARGETS} VaneRenderProbe VanePerfRender VanePresetGen VanePresetExport VaneSelfTest)
        if(TARGET ${_t})
            target_link_libraries(${_t} PRIVATE vane_extra_models)
            target_compile_definitions(${_t} PRIVATE VANE_HAS_EXTRA_MODELS=1)
            if(_vane_extra_panel)
                target_link_libraries(${_t} PRIVATE VaneExtraPanel)
                target_compile_definitions(${_t} PRIVATE VANE_EXTRA_PANEL=1)
            endif()
        endif()
    endforeach()
    # Optional: the folder's own self tests (an INTERFACE library vane_extra_models_tests).
    if(TARGET vane_extra_models_tests AND TARGET VaneSelfTest)
        target_link_libraries(VaneSelfTest PRIVATE vane_extra_models_tests)
    endif()
endif()

# The data folder (Identity above) for every target that reads or writes presets and settings.
foreach(_t ${VANE_PLUGIN_TARGETS} VaneRenderProbe VanePerfRender VanePresetGen VanePresetExport VaneSelfTest)
    if(TARGET ${_t})
        target_compile_definitions(${_t} PRIVATE VANE_DATA_FOLDER="${VANE_DATA_FOLDER}")
    endif()
endforeach()

# ── Cushion, the section reverb, built with Vane ──────────────────────────────
# Cushion is its own plugin (an audio effect with its own panel: Cushion/README.md). On macOS it is built here
# too, so the build that makes Vane and Vane FX also makes Cushion (AU and VST3 on macOS, VST3 and LV2 on Linux,
# VST3 on Windows), installed beside Vane's when ENKERLI_INSTALL_PLUGINS is on. Only the plugin: its tools and
# tests stay in Cushion's own build (cmake -S Cushion). -DVANE_BUILD_CUSHION=OFF to skip it.
option(VANE_BUILD_CUSHION "Also build Cushion, the section reverb (its own plugin)" ON)
if(VANE_BUILD_CUSHION AND NOT IS_IOS AND NOT VANE_LINUX_HEADLESS)
    set(CUSHION_PLUGIN ON CACHE BOOL "" FORCE)
    add_subdirectory(Cushion)
endif()
