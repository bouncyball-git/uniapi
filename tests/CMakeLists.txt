# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0

# The self-test: a console program that drives a real web view through calls, events, binary
# data, coroutines, streams, DOM command lists and page reloads; the exit code is 0 when every
# check passes.
# Started directly it keeps the window open with the results; ctest passes --exit so each run
# closes by itself without taking keyboard focus.
add_executable(uniapi_test selftest/main.cpp)
uniapi_icon(uniapi_test)
set_target_properties(uniapi_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_test PRIVATE uniapi)
# C++20 for the coroutine checks (uniapi/coro.hpp); the library itself and hello stay C++17.
target_compile_features(uniapi_test PRIVATE cxx_std_20)
# COMPRESS: compression is off by default, and this test checks it (a compressed file comes back
# whole, read and served).
uniapi_embed(uniapi_test selftest_web "${CMAKE_CURRENT_SOURCE_DIR}/selftest/web" COMPRESS)
# Whether its files were compressed (only the embed tool does it): the checks of embedded files
# expect it then.
if(TARGET uniapi_embed_tool)
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_COMPRESSED=1)
else()
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_COMPRESSED=0)
endif()
# ...and minified (esbuild with UNIAPI_EMBED_MINIFY).
if(TARGET uniapi_embed_tool AND UNIAPI_EMBED_MINIFY AND UNIAPI_ESBUILD_EXECUTABLE)
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_MINIFIED=1)
else()
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_MINIFIED=0)
endif()
# ...and its .html, .svg and .json minified (tdewolff/minify).
if(TARGET uniapi_embed_tool AND UNIAPI_EMBED_MINIFY AND UNIAPI_MINIFY_EXECUTABLE)
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_MINIFIED_MARKUP=1)
else()
    target_compile_definitions(uniapi_test PRIVATE UNIAPI_TEST_EMBED_MINIFIED_MARKUP=0)
endif()

add_test(NAME api.shared-memory COMMAND uniapi_test --exit)
add_test(NAME api.fetch COMMAND uniapi_test --no-shared-memory --exit)

# The windows test: App::openWindow against real web views (further windows' pages, their calls,
# events, binary data and streams, one stream reaching two windows, a modal window, closing).
# On Linux the modal check can't look at the main window's input (taken as passed there: the
# modal test below checks it with clicks);
# on macOS it asks Cocoa whether the main window may take input (windows/mac.mm).
add_executable(uniapi_windows_test windows/main.cpp)
if(APPLE)
    target_sources(uniapi_windows_test PRIVATE windows/mac.mm)
    set_source_files_properties(windows/mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
uniapi_icon(uniapi_windows_test)
set_target_properties(uniapi_windows_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_windows_test PRIVATE uniapi)
target_compile_features(uniapi_windows_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_windows_test windows_web "${CMAKE_CURRENT_SOURCE_DIR}/windows/web")
add_test(NAME windows.shared-memory COMMAND uniapi_windows_test --exit)
add_test(NAME windows.fetch COMMAND uniapi_windows_test --no-shared-memory --exit)

# The page-to-page test: Sink::addWindow against real web views. The main window's page fills a
# sink, a further window's page receives the same slots as a stream: intact in that page and C++,
# a slot back only once C++ and the reading page are done (both held in turn), a reading page that
# reloads or a window that closes letting go, removeWindow, a replaced sink keeping its windows.
add_executable(uniapi_pagetopage_test pagetopage/main.cpp)
set_target_properties(uniapi_pagetopage_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_pagetopage_test PRIVATE uniapi)
target_compile_features(uniapi_pagetopage_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_pagetopage_test pagetopage_web "${CMAKE_CURRENT_SOURCE_DIR}/pagetopage/web")
add_test(NAME pagetopage.shared-memory COMMAND uniapi_pagetopage_test --exit)
add_test(NAME pagetopage.fetch COMMAND uniapi_pagetopage_test --no-shared-memory --exit)

# The lifecycle test: windows hidden and shown again (startHidden, hide, show, visible) and
# closing the app decides (onCloseRequested): the user closing a window, by the platform's own
# close (WM_CLOSE, gtk_window_close, performClose:), and on macOS Quit (Cmd+Q); and openDevTools
# opening the Web Inspector's window (Linux; n/a elsewhere). Its helpers find
# the windows by title: lifecycle/linux.cpp (GTK), lifecycle/mac.mm, Win32 in main.cpp.
add_executable(uniapi_lifecycle_test lifecycle/main.cpp)
if(APPLE)
    target_sources(uniapi_lifecycle_test PRIVATE lifecycle/mac.mm)
    set_source_files_properties(lifecycle/mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(UNIX)
    target_sources(uniapi_lifecycle_test PRIVATE lifecycle/linux.cpp)
    target_link_libraries(uniapi_lifecycle_test PRIVATE ${uniapi_webkit})
endif()
uniapi_icon(uniapi_lifecycle_test)
set_target_properties(uniapi_lifecycle_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_lifecycle_test PRIVATE uniapi)
target_compile_features(uniapi_lifecycle_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_lifecycle_test lifecycle_web "${CMAKE_CURRENT_SOURCE_DIR}/lifecycle/web")
add_test(NAME lifecycle COMMAND uniapi_lifecycle_test --exit)
set_tests_properties(lifecycle PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

# The desktop test: what crosses between the app and the desktop. The clipboard both ways (as
# other programs see it: wl-copy/wl-paste or xclip on Linux, pbcopy/pbpaste, PowerShell), links
# and new windows to other sites going outside (onExternalURL), a file: navigation refused, files
# dropped on the window (macOS, a drag as AppKit makes one: desktop/mac.mm), and a second launch handed to
# the running app (singleInstance: the test starts itself again).
add_executable(uniapi_desktop_test desktop/main.cpp)
if(APPLE)
    target_sources(uniapi_desktop_test PRIVATE desktop/mac.mm)
    set_source_files_properties(desktop/mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(UNIX)
    target_sources(uniapi_desktop_test PRIVATE desktop/linux.cpp)
endif()
# Its details (Windows: Properties > Details), which it reads back from its .exe (version.lib).
uniapi_icon(uniapi_desktop_test NAME "uniapi desktop test" VERSION 1.2.3 COMPANY "uniapi"
            COPYRIGHT "© uniapi" COMMENTS "The desktop test's \"details\"")
set_target_properties(uniapi_desktop_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_desktop_test PRIVATE uniapi)
if(WIN32)
    target_link_libraries(uniapi_desktop_test PRIVATE version)
endif()
target_compile_features(uniapi_desktop_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_desktop_test desktop_web "${CMAKE_CURRENT_SOURCE_DIR}/desktop/web")
add_test(NAME desktop COMMAND uniapi_desktop_test --exit)
set_tests_properties(desktop PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

# The icon test: what uniapi_icon() writes into a Windows program (the resource script for the
# icon and the program's details, which versions it takes), on every platform; compiled with
# MinGW's windres where that is installed. No window.
add_test(NAME icon COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_SOURCE_DIR}/icon/check.cmake")

# The embed test: uniapi_embed()'s BUNDLE, by running the embed tool on tests/embed/web: entries
# bundled with what they import, the parts not embedded by themselves. No window. Where the
# tool and an esbuild are there.
if(TARGET uniapi_embed_tool AND UNIAPI_ESBUILD_EXECUTABLE)
    add_test(NAME embed COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:uniapi_embed_tool>" "-DESBUILD=${UNIAPI_ESBUILD_EXECUTABLE}"
                                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/embed-test" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed/check.cmake")
    # ...and when building for another system: the tool is then built for this one.
    add_test(NAME embed.cross COMMAND ${CMAKE_COMMAND} "-DGENERATOR=${CMAKE_GENERATOR}" "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
                                      "-DESBUILD=${UNIAPI_ESBUILD_EXECUTABLE}" "-DMINIZ=${miniz_SOURCE_DIR}"
                                      "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/embed-cross-test" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed/cross.cmake")
endif()

# The placement test: where a window is and how (size, position, centring, minimised, maximised
# and its normal size, on top, onPlacementChanged), a placement put back (and one off every screen
# landing on one), and a window's placement remembered between openings. Where windows can't be
# placed (Linux: Wayland, GTK 4) the checks needing a position are n/a.
add_executable(uniapi_placement_test placement/main.cpp)
uniapi_icon(uniapi_placement_test)
set_target_properties(uniapi_placement_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_placement_test PRIVATE uniapi)
target_compile_features(uniapi_placement_test PRIVATE cxx_std_20)  # its flow is a coroutine
if(uniapi_gtk_found STREQUAL "3")
    target_compile_definitions(uniapi_placement_test PRIVATE UNIAPI_TEST_GTK3=1)
endif()
uniapi_embed(uniapi_placement_test placement_web "${CMAKE_CURRENT_SOURCE_DIR}/placement/web")
add_test(NAME placement COMMAND uniapi_placement_test --exit)
set_tests_properties(placement PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)

# The C API test: a C program (compiled as C, which also checks that uniapi.h is valid C)
# driving a page through uniapi.h; exits with 0 when every check passes. Like the self-test,
# started directly it keeps the window open with the results; ctest passes --exit.
add_executable(uniapi_test_c c_api/main.c)
uniapi_icon(uniapi_test_c)
set_target_properties(uniapi_test_c PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} C_STANDARD 99)
target_link_libraries(uniapi_test_c PRIVATE uniapi)
uniapi_embed(uniapi_test_c c_api_web "${CMAKE_CURRENT_SOURCE_DIR}/c_api/web")
add_test(NAME c-api.shared-memory COMMAND uniapi_test_c --exit)
add_test(NAME c-api.fetch COMMAND uniapi_test_c --no-shared-memory --exit)

set_tests_properties(api.shared-memory api.fetch c-api.shared-memory c-api.fetch
                     PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

# The checker: the checks that need a person (dialogs, window options, icon, full screen, a
# dialog before run()), one button each. Built next to the tests; not run by ctest.
add_executable(uniapi_checker checker/main.cpp)
uniapi_icon(uniapi_checker)
set_target_properties(uniapi_checker PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_checker PRIVATE uniapi)
uniapi_embed(uniapi_checker checker_web "${CMAKE_CURRENT_SOURCE_DIR}/checker/web")

# The C checker: the same by hand through the C API (uniapi_alert and the dialogs are the C
# functions the C API test can't call unattended). Compiled as C; not run by ctest.
add_executable(uniapi_checker_c checker_c/main.c)
uniapi_icon(uniapi_checker_c)
set_target_properties(uniapi_checker_c PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} C_STANDARD 99)
target_link_libraries(uniapi_checker_c PRIVATE uniapi)
uniapi_embed(uniapi_checker_c checker_c_web "${CMAKE_CURRENT_SOURCE_DIR}/checker_c/web")

# The latency probe: how long messages take between C++ and the page (each way, idle and busy),
# how long C++'s answer to a click takes to come back, and binary data each way (--binary). A
# measure to run by hand (--exit: the messages part only, printed; --binary: binary data only,
# printed); not run by ctest.
add_executable(uniapi_latency latency/main.cpp)
uniapi_icon(uniapi_latency)
set_target_properties(uniapi_latency PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_latency PRIVATE uniapi)
uniapi_embed(uniapi_latency latency_web "${CMAKE_CURRENT_SOURCE_DIR}/latency/web")

# The tray test: icons in the real tray (macOS's menu bar, Windows' notification area, the Linux
# host's StatusNotifierWatcher), their menus chosen through the platform where it can be driven,
# remove() and the App's end taking them away, and the C API. Without a tray (stock GNOME) it
# says so and is skipped: nothing to check.
add_executable(uniapi_tray_test trayicon/main.cpp)
uniapi_icon(uniapi_tray_test)
set_target_properties(uniapi_tray_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_tray_test PRIVATE uniapi uniapi_tray)
target_include_directories(uniapi_tray_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/tray")
target_compile_features(uniapi_tray_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_tray_test trayicon_web "${CMAKE_CURRENT_SOURCE_DIR}/trayicon/web")
add_test(NAME tray COMMAND uniapi_tray_test --exit)
set_tests_properties(tray PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE SKIP_RETURN_CODE 3)

# The strict calls test: AppOptions::strictCalls refusing an extra argument and an unknown field
# (strict), and letting them through as before (--loose).
add_executable(uniapi_strict_test strict/main.cpp)
uniapi_icon(uniapi_strict_test)
set_target_properties(uniapi_strict_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_strict_test PRIVATE uniapi)
uniapi_embed(uniapi_strict_test strict_web "${CMAKE_CURRENT_SOURCE_DIR}/strict/web")
add_test(NAME strict COMMAND uniapi_strict_test --exit)
add_test(NAME strict.loose COMMAND uniapi_strict_test --loose --exit)
set_tests_properties(strict strict.loose PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

# The permissions test: App::allow, which page may call what, and the ways round it (a changed
# address, document.open, Back, other spellings), with shared memory and without.
add_executable(uniapi_permissions_test permissions/main.cpp)
set_target_properties(uniapi_permissions_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_link_libraries(uniapi_permissions_test PRIVATE uniapi)
target_compile_features(uniapi_permissions_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_permissions_test permissions_web "${CMAKE_CURRENT_SOURCE_DIR}/permissions/web")
add_test(NAME permissions.shared-memory COMMAND uniapi_permissions_test --exit)
add_test(NAME permissions.fetch COMMAND uniapi_permissions_test --no-shared-memory --exit)
set_tests_properties(permissions.shared-memory permissions.fetch PROPERTIES TIMEOUT 100 RUN_SERIAL TRUE)

# The updater tests: what counts as a release, unpacking, and the swap ended at every step (no
# window); then real apps that update themselves from a server on this machine.
add_executable(uniapi_updater_files_test updater/files.cpp)
set_target_properties(uniapi_updater_files_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
# uniapi: miniz, which the updater takes from it.
target_link_libraries(uniapi_updater_files_test PRIVATE uniapi_updater_files uniapi)
add_test(NAME updater.files COMMAND uniapi_updater_files_test "${CMAKE_CURRENT_SOURCE_DIR}/updater/files")
set_tests_properties(updater.files PROPERTIES TIMEOUT 300)  # thousands of flushes to the disk: slow on some

add_executable(uniapi_updater_test updater/main.cpp updater/capp.c)
set_target_properties(uniapi_updater_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_include_directories(uniapi_updater_test PRIVATE "${PROJECT_SOURCE_DIR}/src")  # an app for both APIs (c_internal.hpp)
target_compile_definitions(uniapi_updater_test PRIVATE UNIAPI_UPDATER_FILES="${CMAKE_CURRENT_SOURCE_DIR}/updater/files")
target_link_libraries(uniapi_updater_test PRIVATE uniapi_updater uniapi_updater_files uniapi)
if(WIN32)
    target_compile_definitions(uniapi_updater_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_definitions(uniapi_updater_files_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(uniapi_updater_test PRIVATE ws2_32)
endif()
uniapi_embed(uniapi_updater_test updater_web "${CMAKE_CURRENT_SOURCE_DIR}/updater/web")
add_dependencies(uniapi_updater_test uniapi_release)
if(TARGET uniapi_webext)
    set(uniapi_updater_test_extension $<TARGET_FILE_DIR:uniapi_webext>)
endif()
add_test(NAME updater.update COMMAND uniapi_updater_test $<TARGET_FILE:uniapi_release> ${uniapi_updater_test_extension})
set_tests_properties(updater.update PROPERTIES TIMEOUT 200 RUN_SERIAL TRUE)

# The remote test: uniapi::Remote's server and a page over it, with cpp-httplib's client in place of
# a browser; then the same library in a real one, where there is one (Linux, macOS).
if(TARGET uniapi_remote)
    add_executable(uniapi_remote_test remote/main.cpp)
    set_target_properties(uniapi_remote_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    target_include_directories(uniapi_remote_test PRIVATE "${PROJECT_SOURCE_DIR}/src")  # an app for both APIs (c_internal.hpp)
    target_link_libraries(uniapi_remote_test PRIVATE uniapi uniapi_remote uniapi_httplib)
    uniapi_embed(uniapi_remote_test remote_test_web "${CMAKE_CURRENT_SOURCE_DIR}/remote/web")
    add_test(NAME remote COMMAND uniapi_remote_test)
    set_tests_properties(remote PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    if(NOT WIN32)
        find_program(UNIAPI_TEST_BROWSER NAMES google-chrome-stable google-chrome chromium chromium-browser microsoft-edge-stable firefox
            DOC "The browser the remote test runs its page in")
        if(UNIAPI_TEST_BROWSER)
            add_test(NAME remote.browser COMMAND uniapi_remote_test --browser "${UNIAPI_TEST_BROWSER}")
            set_tests_properties(remote.browser PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
        endif()
    endif()
endif()

# The modal test (Linux): a modal window keeps clicks from the main window. GTK 3: clicks made
# inside the app (modal/linux.cpp), automatic. GTK 4 can't make events: there ctest counts it as
# skipped (exit code 3); --by-hand has you click.
if(UNIX AND NOT APPLE)
    add_executable(uniapi_modal_test modal/main.cpp modal/linux.cpp)
    uniapi_icon(uniapi_modal_test)
    set_target_properties(uniapi_modal_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    target_link_libraries(uniapi_modal_test PRIVATE uniapi ${uniapi_webkit})
    if(uniapi_gtk_define)
        target_compile_definitions(uniapi_modal_test PRIVATE ${uniapi_gtk_define})
    endif()
    target_compile_features(uniapi_modal_test PRIVATE cxx_std_20)  # its flow is a coroutine
    uniapi_embed(uniapi_modal_test modal_web "${CMAKE_CURRENT_SOURCE_DIR}/modal/web")
    add_test(NAME modal COMMAND uniapi_modal_test)
    set_tests_properties(modal PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE SKIP_RETURN_CODE 3)

    # The drop test (Linux): files dragged onto a window with a mouse, on a hidden X screen of its
    # own (Xvfb, xdotool; without them skipped).
    add_executable(uniapi_drop_test drop/main.cpp drop/source.c)
    set_target_properties(uniapi_drop_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    target_link_libraries(uniapi_drop_test PRIVATE uniapi ${uniapi_webkit})
    if(uniapi_gtk_define)
        target_compile_definitions(uniapi_drop_test PRIVATE ${uniapi_gtk_define})
    endif()
    uniapi_embed(uniapi_drop_test drop_web "${CMAKE_CURRENT_SOURCE_DIR}/drop/web")
    add_test(NAME drop COMMAND uniapi_drop_test)
    set_tests_properties(drop PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE SKIP_RETURN_CODE 3)
endif()

# The underlay test: Window::setUnderlay against a real web view, checked by the window's pixels
# (the layer where the page is transparent, the page where it is opaque, the background once it is
# taken away; resizes; a further window). Its platform part: a layer of one colour, and the window
# read back (Windows: PrintWindow; macOS: CGWindowListCreateImage; Linux can't read the screen:
# those checks are reported as not checked).
add_executable(uniapi_underlay_test underlay/main.cpp)
if(WIN32)
    target_sources(uniapi_underlay_test PRIVATE underlay/surface_windows.cpp)
    target_link_libraries(uniapi_underlay_test PRIVATE d3d11 dxgi)
elseif(APPLE)
    target_sources(uniapi_underlay_test PRIVATE underlay/surface_macos.mm)
    set_source_files_properties(underlay/surface_macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(uniapi_underlay_test PRIVATE "-framework Cocoa" "-framework QuartzCore")
else()
    target_sources(uniapi_underlay_test PRIVATE underlay/surface_linux.cpp)
    target_link_libraries(uniapi_underlay_test PRIVATE ${uniapi_webkit})
    if(uniapi_gtk_define)
        target_compile_definitions(uniapi_underlay_test PRIVATE ${uniapi_gtk_define})
    endif()
endif()
target_link_libraries(uniapi_underlay_test PRIVATE uniapi)
uniapi_icon(uniapi_underlay_test)
set_target_properties(uniapi_underlay_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
target_compile_features(uniapi_underlay_test PRIVATE cxx_std_20)  # its flow is a coroutine
uniapi_embed(uniapi_underlay_test underlay_test_web "${CMAKE_CURRENT_SOURCE_DIR}/underlay/web")
add_test(NAME underlay COMMAND uniapi_underlay_test --exit)
