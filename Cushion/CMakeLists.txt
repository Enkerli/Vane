# Cushion: a reverb for wind and voice sections, after a small woody rehearsal room (docs/DESIGN.md).
# The DSP core (Source/CushionReverb.h) needs nothing but the C++ standard library; the tools and tests build
# without JUCE:
#   cmake -S Cushion -B Cushion/build && cmake --build Cushion/build && ctest --test-dir Cushion/build
#   Cushion/build/cushion-measure [--wav DIR] [--sweep]
# The plugin (Plugin/): JUCE from -DJUCE_PATH=..., $JUCE_PATH, a JUCE beside the repository, or fetched:
#   cmake -S Cushion -B Cushion/build-plugin -DCUSHION_PLUGIN=ON && cmake --build Cushion/build-plugin
#   Cushion/build-plugin/cushion-hostcheck_artefacts/Release/cushion-hostcheck <the built Cushion.vst3 or .lv2>
cmake_minimum_required(VERSION 3.22)
project(Cushion VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

add_library(cushion_core INTERFACE)
target_include_directories(cushion_core INTERFACE Source)

# the tools and tests run on a desktop (on iPadOS only the plugin is built; inside Vane's build, only the plugin too)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND PROJECT_IS_TOP_LEVEL)
    add_executable(cushion-measure cli/cushion_measure.cpp)
    target_link_libraries(cushion-measure PRIVATE cushion_core)

    enable_testing()
    add_executable(cushion-tests tests/cushion_tests.cpp)
    target_link_libraries(cushion-tests PRIVATE cushion_core)
    add_test(NAME cushion-tests COMMAND cushion-tests)

    foreach(_t cushion-measure cushion-tests)
        if(NOT MSVC)
            target_compile_options(${_t} PRIVATE -Wall -Wextra -O2)
        endif()
    endforeach()
endif()

option(CUSHION_PLUGIN "Build the plugin (needs JUCE)" OFF)
if(CUSHION_PLUGIN)
    include(Plugin/Plugin.cmake)
endif()
