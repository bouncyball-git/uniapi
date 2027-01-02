# Copyright (C) 2027 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# The remote: the app's page in the browsers of phones and other computers on the network.
# Links uniapi_remote, the part only apps that offer it carry.
add_executable(uniapi_remote_example WIN32 main.cpp)  # the program is uniapi_remote (uniapi_remote: the library)
uniapi_icon(uniapi_remote_example)  # the uniapi logo on the .exe, the taskbar and its windows (Windows)
set_target_properties(uniapi_remote_example PROPERTIES
    OUTPUT_NAME uniapi_remote
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_remote_example PRIVATE uniapi uniapi_remote)
if(MSVC)
    # A GUI app (no console window) that still starts at a portable main().
    target_link_options(uniapi_remote_example PRIVATE /ENTRY:mainCRTStartup)
endif()
uniapi_embed(uniapi_remote_example remote_example_web "${CMAKE_CURRENT_SOURCE_DIR}/web")
uniapi_install(uniapi_remote_example)
