# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Luke Faez
set(host_test_sources
    main.cpp
    ${VST3_SDK_ROOT}/public.sdk/source/common/memorystream.cpp
    ${VST3_SDK_ROOT}/public.sdk/source/vst/hosting/plugprovider.cpp
    ${VST3_SDK_ROOT}/public.sdk/source/vst/moduleinfo/moduleinfoparser.cpp
    ${VST3_SDK_ROOT}/public.sdk/source/vst/vstpresetfile.cpp
)
if(SMTG_WIN)
    list(APPEND host_test_sources ${VST3_SDK_ROOT}/public.sdk/source/vst/hosting/module_win32.cpp)
elseif(SMTG_MAC)
    list(APPEND host_test_sources ${VST3_SDK_ROOT}/public.sdk/source/vst/hosting/module_mac.mm)
else()
    list(APPEND host_test_sources ${VST3_SDK_ROOT}/public.sdk/source/vst/hosting/module_linux.cpp)
endif()
add_executable(vst3_host_test ${host_test_sources})
target_link_libraries(vst3_host_test PRIVATE sdk_hosting sdk)
if(SMTG_LINUX)
    target_link_libraries(vst3_host_test PRIVATE ${CMAKE_DL_LIBS} stdc++fs)
endif()
if(SMTG_MAC)
    target_link_libraries(vst3_host_test PRIVATE "-framework Cocoa")
    set_source_files_properties(${VST3_SDK_ROOT}/public.sdk/source/vst/hosting/module_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()
add_dependencies(vst3_host_test LuhPiano)
