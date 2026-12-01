# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# A native layer under the page (Window::setUnderlay): Direct3D 11 on Windows, Metal on macOS,
# OpenGL in a GtkGLArea on Linux.
add_executable(uniapi_underlay WIN32 main.cpp)
if(WIN32)
    target_sources(uniapi_underlay PRIVATE layer_windows.cpp)
    target_link_libraries(uniapi_underlay PRIVATE d3d11 dxgi)
elseif(APPLE)
    target_sources(uniapi_underlay PRIVATE layer_macos.mm)
    set_source_files_properties(layer_macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(uniapi_underlay PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Cocoa")
else()
    # The same GTK the library uses (GTK 4 or 3: uniapi_webkit holds it); the layer is a GtkGLArea.
    target_sources(uniapi_underlay PRIVATE layer_linux.cpp)
    target_link_libraries(uniapi_underlay PRIVATE ${uniapi_webkit})
    if(uniapi_gtk_define)
        target_compile_definitions(uniapi_underlay PRIVATE ${uniapi_gtk_define})
    endif()
    # OpenGL through epoxy, as GTK itself (GTK 4 and 3 both depend on it).
    pkg_check_modules(UNIAPI_EPOXY REQUIRED IMPORTED_TARGET epoxy)
    target_link_libraries(uniapi_underlay PRIVATE PkgConfig::UNIAPI_EPOXY)
endif()
uniapi_icon(uniapi_underlay)
set_target_properties(uniapi_underlay PROPERTIES
    OUTPUT_NAME uniapi_underlay
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_underlay PRIVATE uniapi)
if(MSVC)
    target_link_options(uniapi_underlay PRIVATE /ENTRY:mainCRTStartup)
endif()
uniapi_embed(uniapi_underlay underlay_web "${CMAKE_CURRENT_SOURCE_DIR}/web")
uniapi_install(uniapi_underlay)
