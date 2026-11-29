# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
# ---------------------------------------------------------------------------------------------
# sim_model: plugin-format-neutral contracts. Pure C++20, no DSP, no GUI, no SDK.
# ---------------------------------------------------------------------------------------------
add_library(sim_model STATIC
    model/src/Param.cpp
    model/src/Descriptor.cpp
    model/src/StateCodec.cpp
    model/src/MidiMap.cpp
)
target_include_directories(sim_model PUBLIC model/include)
target_compile_features(sim_model PUBLIC cxx_std_20)
set_target_properties(sim_model PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(sim_model PUBLIC /utf-8 /Zc:__cplusplus)
    target_compile_definitions(sim_model PUBLIC _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(sim_model PRIVATE /W4 /wd4100)
else()
    target_compile_options(sim_model PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------------------------
# sim_dsp: physics design + realtime engine + IProcessor implementation + descriptor emission.
# ---------------------------------------------------------------------------------------------
add_library(sim_dsp STATIC
    dsp/src/PianoDescriptor.cpp
    dsp/src/Physics.cpp
    dsp/src/Tuning.cpp
    dsp/src/Design.cpp
    dsp/src/DesignWorker.cpp
    dsp/src/Engine.cpp
    dsp/src/WorkerPool.cpp
    dsp/src/Processor.cpp
)
target_include_directories(sim_dsp PUBLIC dsp/include PRIVATE dsp/src)
target_link_libraries(sim_dsp PUBLIC sim_model)
set_target_properties(sim_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
find_package(Threads REQUIRED)
target_link_libraries(sim_dsp PUBLIC Threads::Threads)
if(MSVC)
    target_compile_options(sim_dsp PRIVATE /W4 /wd4100 /wd4127 /wd4324 /fp:fast /O2)
    if(SIM_ENABLE_AVX2 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_compile_options(sim_dsp PRIVATE /arch:AVX2)
    endif()
else()
    target_compile_options(sim_dsp PRIVATE -Wall -Wextra -Wno-unused-parameter -ffast-math -fno-finite-math-only)
    if(SIM_ENABLE_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(sim_dsp PRIVATE -mavx2 -mfma)
    endif()
endif()
