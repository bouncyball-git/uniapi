# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# The target uniapi_embed_tool (tools/embed), which uniapi_embed() runs during the build, so on
# the machine that builds. Usually it is built like everything else. When the build is for
# another system or CPU, its programs don't run here: then the tool is built by itself, for this
# machine, while CMake configures, and a cross build minifies, bundles and compresses as any
# other does.
#
#   UNIAPI_EMBED_TOOL     a finished uniapi_embed_tool to use instead of building one
#   UNIAPI_HOST_CC, UNIAPI_HOST_CXX   the compilers for programs that run here (empty: CMake finds
#                         them; the build's own CC, CXX and flags are for the other system)
#
# With neither a tool nor a compiler for this machine there is no target, and a warning:
# uniapi_embed() then embeds with a CMake script (embed_files.cmake), files as they are.
# Included after miniz is there (miniz_SOURCE_DIR).

set(UNIAPI_EMBED_TOOL "" CACHE FILEPATH "a finished uniapi_embed_tool for the machine that builds (empty: built)")
set(UNIAPI_HOST_CC "" CACHE FILEPATH "when building for another system: the C compiler for programs that run here (empty: found)")
set(UNIAPI_HOST_CXX "" CACHE FILEPATH "when building for another system: the C++ compiler for programs that run here (empty: found)")

# Whether this build's programs are for another machine than this one. CMAKE_CROSSCOMPILING says
# it for a toolchain file; not for MSVC's or Xcode's other CPUs.
set(uniapi_foreign OFF)
if(CMAKE_CROSSCOMPILING)
    set(uniapi_foreign ON)
elseif(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^ARM" AND NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    set(uniapi_foreign ON)  # (the other way round, Windows on ARM64 runs x64 programs)
elseif(APPLE AND CMAKE_OSX_ARCHITECTURES AND NOT CMAKE_HOST_SYSTEM_PROCESSOR IN_LIST CMAKE_OSX_ARCHITECTURES)
    set(uniapi_foreign ON)
endif()

# Builds the tool for this machine; `out` is its path, or empty with the reason in `why`.
function(uniapi_build_host_tool out why)
    set(source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/embed")
    set(build "${CMAKE_CURRENT_BINARY_DIR}/uniapi_host_tools")
    set(options "-DCMAKE_BUILD_TYPE=Release" "-Dminiz_SOURCE_DIR=${miniz_SOURCE_DIR}")
    if(UNIAPI_HOST_CC)
        list(APPEND options "-DCMAKE_C_COMPILER=${UNIAPI_HOST_CC}")
    endif()
    if(UNIAPI_HOST_CXX)
        list(APPEND options "-DCMAKE_CXX_COMPILER=${UNIAPI_HOST_CXX}")
    endif()
    if(CMAKE_HOST_WIN32 AND NOT UNIAPI_HOST_CXX)
        # Visual Studio's generator (Windows' default) finds its compiler for a CPU by itself; the
        # cl.exe of this build's environment is the other CPU's.
        if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
            list(APPEND options -A ARM64)
        else()
            list(APPEND options -A x64)
        endif()
    else()
        list(APPEND options -G "${CMAKE_GENERATOR}")
        if(CMAKE_MAKE_PROGRAM)
            list(APPEND options "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
        endif()
    endif()
    # The environment of a cross build (an SDK's setup script) names the other system's tools.
    set(clean "${CMAKE_COMMAND}" -E env)
    foreach(name CC CXX CPPFLAGS CFLAGS CXXFLAGS LDFLAGS SDKROOT CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR
                 CMAKE_GENERATOR_PLATFORM CMAKE_GENERATOR_TOOLSET CMAKE_OSX_ARCHITECTURES)
        list(APPEND clean "--unset=${name}")
    endforeach()
    set(tool "${build}/uniapi_embed_tool")
    if(CMAKE_HOST_WIN32)
        string(APPEND tool ".exe")
    endif()
    message(STATUS "uniapi: building the embed tool for this machine (${CMAKE_HOST_SYSTEM_NAME}/${CMAKE_HOST_SYSTEM_PROCESSOR})")
    execute_process(COMMAND ${clean} "${CMAKE_COMMAND}" -S "${source}" -B "${build}" ${options}
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(result EQUAL 0)
        execute_process(COMMAND ${clean} "${CMAKE_COMMAND}" --build "${build}" --config Release
                        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    endif()
    if(result EQUAL 0)
        set(${out} "${tool}" PARENT_SCOPE)
    else()
        set(${out} "" PARENT_SCOPE)
        set(${why} "${output}" PARENT_SCOPE)
    endif()
endfunction()

set(uniapi_host_tool "${UNIAPI_EMBED_TOOL}")
if(uniapi_foreign AND NOT uniapi_host_tool)
    set(uniapi_host_why "")
    uniapi_build_host_tool(uniapi_host_tool uniapi_host_why)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 "${CMAKE_CURRENT_LIST_DIR}/../tools/embed/embed.cpp" "${CMAKE_CURRENT_LIST_DIR}/../tools/embed/shaders.hpp"
                 "${CMAKE_CURRENT_LIST_DIR}/../tools/embed/CMakeLists.txt")
    if(NOT uniapi_host_tool)
        message(WARNING "uniapi: no embed tool for this machine: pages are embedded as they are (not minified, not compressed), "
                        "and uniapi_embed()'s BUNDLE is refused. Install a C++ compiler for this machine, or name one with "
                        "UNIAPI_HOST_CC and UNIAPI_HOST_CXX, or a finished tool with UNIAPI_EMBED_TOOL.\n${uniapi_host_why}")
    endif()
endif()
if(uniapi_host_tool)
    # Without arguments it says how it is used and ends with 2: so it runs here.
    execute_process(COMMAND "${uniapi_host_tool}" RESULT_VARIABLE uniapi_host_result OUTPUT_QUIET ERROR_VARIABLE uniapi_host_output)
    if(NOT uniapi_host_result EQUAL 2 OR NOT uniapi_host_output MATCHES "uniapi_embed_tool")
        message(FATAL_ERROR "uniapi: ${uniapi_host_tool} is not a uniapi_embed_tool that runs on this machine (${uniapi_host_result})")
    endif()
    add_executable(uniapi_embed_tool IMPORTED GLOBAL)
    set_target_properties(uniapi_embed_tool PROPERTIES IMPORTED_LOCATION "${uniapi_host_tool}")
elseif(NOT uniapi_foreign)
    add_subdirectory(tools/embed)
    uniapi_icon(uniapi_embed_tool)
endif()
