# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# The project tests/embed/cross.cmake builds: uniapi_embed() for a system that isn't this one.
# Nothing is compiled for that system, so no cross compiler is needed: only the embed tool is
# built, for this one, and run.
cmake_minimum_required(VERSION 3.18)
project(embed_cross LANGUAGES NONE)
include(../../../cmake/UniapiEmbedTool.cmake)
include(../../../cmake/UniapiEmbed.cmake)
set(UNIAPI_EMBED_MINIFY ON)
set(UNIAPI_ESBUILD_EXECUTABLE "${ESBUILD}")
add_custom_target(app ALL)
uniapi_embed(app cross_web "${CMAKE_CURRENT_SOURCE_DIR}/../web" BUNDLE js/main.js COMPRESS)
