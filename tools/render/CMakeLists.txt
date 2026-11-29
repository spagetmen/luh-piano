# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
add_executable(sim_render main.cpp)
target_link_libraries(sim_render PRIVATE sim_dsp)
