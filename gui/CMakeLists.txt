# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
# ---------------------------------------------------------------------------------------------
# sim_gui: descriptor-driven editor built on VSTGUI's *core* library only (no VST3 plug-in bindings).
# Depends on sim_model (metadata types) - never on sim_dsp, never on a plugin SDK.
# ---------------------------------------------------------------------------------------------
add_library(sim_gui STATIC
    src/Theme.hpp
    src/Theme.cpp
    src/Widgets.hpp
    src/Widgets.cpp
    src/Views.hpp
    src/Views.cpp
    src/Editor.cpp
)
target_include_directories(sim_gui PUBLIC include PRIVATE src ${VST3_SDK_ROOT}/vstgui4)
target_link_libraries(sim_gui PUBLIC sim_model PRIVATE vstgui)
target_compile_features(sim_gui PUBLIC cxx_std_20)
set_target_properties(sim_gui PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(sim_gui PRIVATE /W3 /wd4100 /wd4244 /wd4267 /wd4305)
endif()
if(WIN32)
    target_link_libraries(sim_gui PRIVATE shell32) # ShellExecuteW: links open in the user's browser
endif()
