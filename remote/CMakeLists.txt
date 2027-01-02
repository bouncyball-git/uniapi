# Copyright (C) 2027 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# uniapi remote: the app's pages in browsers on the local network (include/uniapi/remote.hpp; its
# C API include/uniapi/remote.h). An app gets it with
#   target_link_libraries(myapp PRIVATE uniapi_remote)
# and apps that don't link it carry none of it.

# The web server and its WebSockets: cpp-httplib (https://github.com/yhirose/cpp-httplib, MIT), one
# header, compiled in remote.cpp alone. Its own CMake project (which looks for TLS and compression
# libraries) isn't used: SOURCE_SUBDIR names a folder it hasn't.
FetchContent_Declare(
    cpp_httplib
    URL https://github.com/yhirose/cpp-httplib/archive/refs/tags/v0.73.0.tar.gz
    URL_HASH SHA256=edb729bc92a6df6ccc803fca25177a051cc3263397a8e234d12ca1520651da69
    SOURCE_SUBDIR none
)
FetchContent_MakeAvailable(cpp_httplib)
find_package(Threads REQUIRED)

add_library(uniapi_httplib INTERFACE)
target_include_directories(uniapi_httplib SYSTEM INTERFACE "${cpp_httplib_SOURCE_DIR}")
target_link_libraries(uniapi_httplib INTERFACE Threads::Threads)
if(WIN32)
    target_compile_definitions(uniapi_httplib INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(uniapi_httplib INTERFACE ws2_32)
endif()

add_library(uniapi_remote STATIC remote.cpp qr.cpp remote_c.cpp)
target_link_libraries(uniapi_remote PUBLIC uniapi PRIVATE uniapi_httplib)
target_include_directories(uniapi_remote PRIVATE "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(uniapi_remote PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The page that asks for the code, and the browser's side of the connection.
uniapi_embed(uniapi_remote remote_web "${CMAKE_CURRENT_SOURCE_DIR}/web")
