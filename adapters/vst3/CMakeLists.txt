# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
# ---------------------------------------------------------------------------------------------
# VST3 adapter: the only code in the project that includes the VST3 SDK.
# Engine-specific bits live in source/Binding.hpp; everything else is generic over
# (sim::PluginDescriptor, sim::IProcessor) and the format-neutral sim_gui editor.
# ---------------------------------------------------------------------------------------------
set(vst3_sources
    source/Binding.hpp
    source/Common.hpp
    source/StreamUtil.hpp
    source/Vst3Processor.hpp
    source/Vst3Processor.cpp
    source/Vst3Controller.hpp
    source/Vst3Controller.cpp
    source/PlugView.hpp
    source/PlugView.cpp
    source/Factory.cpp
)
if(SMTG_WIN)
    list(APPEND vst3_sources resource/win32resource.rc)
endif()

smtg_add_vst3plugin(LuhPiano PACKAGE_NAME "Luh Piano" SOURCES_LIST ${vst3_sources})
target_compile_features(LuhPiano PRIVATE cxx_std_20)
target_include_directories(LuhPiano PRIVATE source)
target_link_libraries(LuhPiano PRIVATE sdk sim_dsp sim_gui)
if(SMTG_WIN)
    target_compile_options(LuhPiano PRIVATE /W3 /wd4100)
endif()

get_target_property(SIM_BUNDLE LuhPiano SMTG_PLUGIN_PACKAGE_PATH)
if(SMTG_WIN)
    set(SIM_USER_VST3_DIR "$ENV{LOCALAPPDATA}/Programs/Common/VST3")
elseif(SMTG_MAC)
    set(SIM_USER_VST3_DIR "$ENV{HOME}/Library/Audio/Plug-Ins/VST3")
else()
    set(SIM_USER_VST3_DIR "$ENV{HOME}/.vst3")
endif()
add_custom_target(install_user_vst3
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SIM_USER_VST3_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SIM_BUNDLE}" "${SIM_USER_VST3_DIR}/Luh Piano.vst3"
    DEPENDS LuhPiano
    COMMENT "Installing Luh Piano.vst3 to ${SIM_USER_VST3_DIR}")

# Smoke-test host: loads the built bundle like a DAW and checks audio/MIDI/state/strings.
add_subdirectory(${PROJECT_SOURCE_DIR}/tools/vst3_host_test ${PROJECT_BINARY_DIR}/vst3_host_test)
if(SMTG_WIN)
    # Screenshots of every editor page (GUI review without a DAW).
    add_subdirectory(${PROJECT_SOURCE_DIR}/tools/editor_snapshot ${PROJECT_BINARY_DIR}/editor_snapshot)
endif()
