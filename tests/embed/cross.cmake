# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# uniapi_embed() when building for another system (cmake -P; no window, no cross compiler): the
# embed tool is built for this machine, though the environment names another's compilers, and
# pages are bundled and minified as in any build. Without a compiler for this machine CMake
# warns, and BUNDLE is refused.
#
#   cmake -DGENERATOR=<generator> -DMAKE_PROGRAM=<ninja...> -DESBUILD=<esbuild> -DMINIZ=<its folder>
#         -DWORK=<folder> -P tests/embed/cross.cmake

file(REMOVE_RECURSE "${WORK}")
set(failed 0)
macro(check name condition)
    if(${condition})
        message("  pass  ${name}")
    else()
        message("  FAIL  ${name}\n${output}")
        math(EXPR failed "${failed} + 1")
    endif()
endmacro()
function(configure folder)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "CC=another-system-cc" "CXX=another-system-c++" "CFLAGS=-another-flag"
                            "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/cross" -B "${WORK}/${folder}" -G "${GENERATOR}"
                            "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}" -DCMAKE_SYSTEM_NAME=Generic
                            "-DESBUILD=${ESBUILD}" "-Dminiz_SOURCE_DIR=${MINIZ}" ${ARGN}
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    set(result "${result}" PARENT_SCOPE)
    set(output "${output}" PARENT_SCOPE)
endfunction()

configure(build)
check("a build for another system is set up (${result})" "result;EQUAL;0")
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK}/build" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
check("...and embeds its pages (${result})" "result;EQUAL;0")
file(GLOB script "${WORK}/build/uniapi_embed_cross_web.cpp.min/js/main.js")
check("a script was bundled" "script")
if(script)
    file(READ "${script}" output)
    string(FIND "${output}" "the part is in the bundle" part)
    string(FIND "${output}" "// The entry" comment)
    check("...with what it imports, and minified" "NOT;part;EQUAL;-1;AND;comment;EQUAL;-1")
endif()

configure(none "-DUNIAPI_HOST_CC=${WORK}/no-such-cc" "-DUNIAPI_HOST_CXX=${WORK}/no-such-c++")
string(FIND "${output}" "no embed tool for this machine" warning)
string(FIND "${output}" "BUNDLE needs the embed tool" refused)
check("no compiler for this machine: a warning, and BUNDLE is refused" "NOT;warning;EQUAL;-1;AND;NOT;refused;EQUAL;-1;AND;NOT;result;EQUAL;0")

configure(given "-DUNIAPI_EMBED_TOOL=${CMAKE_COMMAND}")
string(FIND "${output}" "is not a uniapi_embed_tool" refused)
check("UNIAPI_EMBED_TOOL naming another program: refused" "NOT;refused;EQUAL;-1;AND;NOT;result;EQUAL;0")

if(failed)
    message(FATAL_ERROR "embed.cross: ${failed} failed")
endif()
message("embed.cross: all checks passed")
