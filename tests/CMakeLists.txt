# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
add_executable(sim_tests
    TestMain.cpp
    test_model.cpp
    test_physics.cpp
    test_engine.cpp
)
target_link_libraries(sim_tests PRIVATE sim_dsp)
target_include_directories(sim_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
    target_compile_options(sim_tests PRIVATE /W3 /wd4100)
endif()
add_test(NAME sim_tests COMMAND sim_tests)
