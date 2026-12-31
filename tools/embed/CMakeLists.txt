# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# uniapi_embed_tool, which runs during the build, so on the machine that builds. Two ways in:
# as part of uniapi (add_subdirectory), or, when uniapi is built for another system or CPU, as a
# project of its own for this one (cmake/UniapiEmbedTool.cmake, which gives miniz_SOURCE_DIR).
cmake_minimum_required(VERSION 3.18)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(uniapi_embed_tool LANGUAGES C CXX)
endif()

add_executable(uniapi_embed_tool embed.cpp "${miniz_SOURCE_DIR}/miniz.c")
set_target_properties(uniapi_embed_tool PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_include_directories(uniapi_embed_tool PRIVATE "${miniz_SOURCE_DIR}")
target_compile_definitions(uniapi_embed_tool PRIVATE MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME
                           MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
if(PROJECT_NAME STREQUAL "uniapi_embed_tool")
    # One place for every generator (no folder per configuration).
    set_target_properties(uniapi_embed_tool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}>")
else()
    set_target_properties(uniapi_embed_tool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
endif()
# Built optimized whatever the build type: it runs at every embed. (MSVC: not in Debug, whose
# run-time checks, /RTC1, refuse /O2.)
if(MSVC)
    target_compile_options(uniapi_embed_tool PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2>)
else()
    target_compile_options(uniapi_embed_tool PRIVATE -O2)
endif()
