# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# uniapi updater: the app looks for a newer version of itself, downloads it, checks its signature,
# puts it in place and starts it (include/uniapi/updater.hpp; its C API include/uniapi/updater.h).
# An app gets it with
#   target_link_libraries(myapp PRIVATE uniapi_updater)
# and apps that don't link it carry none of it. Linux so far: elsewhere there is no such target.
# uniapi-release (release/) makes the releases, for every system.
#
# monocypher/ is Monocypher 4.0.2 (https://monocypher.org, BSD-2-Clause or CC0: LICENCE.md),
# unchanged: Ed25519 and SHA-512.
set(uniapi_updater_miniz MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME)

# What a release is (feed.cpp): for the updater and for the tool.
add_library(uniapi_updater_feed STATIC EXCLUDE_FROM_ALL feed.cpp monocypher/monocypher.c monocypher/monocypher-ed25519.c)
target_compile_features(uniapi_updater_feed PUBLIC cxx_std_17)
target_link_libraries(uniapi_updater_feed PUBLIC nlohmann_json::nlohmann_json)
target_include_directories(uniapi_updater_feed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(uniapi_release release/main.cpp "${miniz_SOURCE_DIR}/miniz.c")
set_target_properties(uniapi_release PROPERTIES OUTPUT_NAME uniapi-release RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_include_directories(uniapi_release PRIVATE "${miniz_SOURCE_DIR}")
target_compile_definitions(uniapi_release PRIVATE ${uniapi_updater_miniz})
target_link_libraries(uniapi_release PRIVATE uniapi_updater_feed)
if(WIN32)
    target_link_libraries(uniapi_release PRIVATE bcrypt)  # random numbers for a key
endif()
if(NOT UNIAPI_BUILD_TOOLS)
    set_target_properties(uniapi_release PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Unpacking and installing, without a window (tests/updater/files.cpp uses them alone). miniz's
    # functions come from uniapi, which has them compiled in.
    add_library(uniapi_updater_files STATIC unzip.cpp install.cpp disk_posix.cpp)
    target_include_directories(uniapi_updater_files PRIVATE "${miniz_SOURCE_DIR}")
    target_compile_definitions(uniapi_updater_files PRIVATE ${uniapi_updater_miniz})
    target_link_libraries(uniapi_updater_files PUBLIC uniapi_updater_feed uniapi)

    add_library(uniapi_updater STATIC updater.cpp updater_c.cpp native_linux.cpp)
    target_include_directories(uniapi_updater PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_include_directories(uniapi_updater PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    # libsoup: WebKitGTK's own, already in every uniapi app on Linux.
    pkg_check_modules(UNIAPI_UPDATER_DEPS REQUIRED IMPORTED_TARGET libsoup-3.0)
    target_link_libraries(uniapi_updater PUBLIC uniapi PRIVATE uniapi_updater_files PkgConfig::UNIAPI_UPDATER_DEPS)
endif()
