# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
cmake_minimum_required(VERSION 3.25)
project(LuhPiano VERSION 0.2.0 LANGUAGES C CXX)

# ---------------------------------------------------------------------------------------------
# Layering (each arrow is the ONLY allowed dependency direction):
#
#   sim_model   format-neutral plugin API + metadata types (params, layout, telemetry, state)
#      ^   ^
#      |   +------------------- sim_gui   (VSTGUI widgets built from metadata; no DSP, no plugin SDK)
#   sim_dsp    physics + realtime engine; *emits* the PluginDescriptor (params/layout/presets)
#      ^                          ^
#      +--- adapters/vst3 --------+   (the only code that includes the VST3 SDK)
#      +--- tools/render              (headless "driver": proves the engine needs no plugin format)
#
# A new format (CLAP, VST2, AU, standalone) is a new folder under adapters/ that links
# sim_dsp + sim_gui and implements sim::IProcessor / sim::gui::IEditorHost glue only.
# ---------------------------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(SIM_BUILD_VST3 "Build the VST3 adapter (needs the VST3 SDK)" ON)
option(SIM_BUILD_GUI "Build the VSTGUI editor library (needs VSTGUI, shipped with the VST3 SDK)" ON)
option(SIM_BUILD_TESTS "Build unit / integration tests" ON)
option(SIM_BUILD_RENDERER "Build the headless offline renderer" ON)
option(SIM_ENABLE_AVX2 "Compile the DSP core for AVX2 (x64 CPUs since ~2013)" ON)

get_property(_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_multi)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
else()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/${CMAKE_BUILD_TYPE})
endif()

set(VST3_SDK_ROOT "" CACHE PATH "Path to the VST3 SDK (folder containing pluginterfaces/, public.sdk/, vstgui4/)")

add_subdirectory(core)

if(SIM_BUILD_RENDERER)
    add_subdirectory(tools/render)
    add_subdirectory(tools/compare)
endif()

if(SIM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(SIM_BUILD_VST3 OR SIM_BUILD_GUI)
    if(NOT VST3_SDK_ROOT)
        message(FATAL_ERROR "Set VST3_SDK_ROOT (e.g. -DVST3_SDK_ROOT=C:/Users/you/dev/sdks/vst3sdk), "
                            "or configure with -DASE_BUILD_VST3=OFF -DASE_BUILD_GUI=OFF for engine/tests only.")
    endif()
    # The SDK also brings VSTGUI. A future CLAP-only build would add vstgui4/vstgui directly instead.
    set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "" FORCE) # validator
    set(SMTG_ENABLE_VSTGUI_SUPPORT ${SIM_BUILD_GUI} CACHE BOOL "" FORCE)
    set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
    set(VSTGUI_STANDALONE OFF CACHE BOOL "" FORCE)
    set(VSTGUI_STANDALONE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(VSTGUI_TOOLS OFF CACHE BOOL "" FORCE)
    set(VSTGUI_DISABLE_UNITTESTS ON CACHE BOOL "" FORCE)
    add_subdirectory(${VST3_SDK_ROOT} ${PROJECT_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)
    smtg_enable_vst3_sdk()
endif()

if(SIM_BUILD_GUI)
    add_subdirectory(gui)
endif()

if(SIM_BUILD_VST3)
    add_subdirectory(adapters/vst3)
endif()
