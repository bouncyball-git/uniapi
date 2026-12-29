// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What the updater needs of the platform (native_linux.cpp, native_macos.mm, native_windows.cpp;
// start_posix.cpp).

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace uniapi::updater {

// One download. Its events come on the UI thread, from the event loop, never inside StartFetch.
// Destroyed, it ends and none come any more (also from within one of them).
class Fetch {
public:
    virtual ~Fetch() = default;
};
struct FetchEvents {
    // The server answered with another address (absolute). Nothing is followed by itself: this
    // download is over.
    std::function<void(const std::string& url)> redirected;
    std::function<void(const char* data, size_t size)> data;
    std::function<void(const std::string& error)> done;  // "": all of it came
};
using Post = std::function<void(std::function<void()>)>;  // App::post
std::unique_ptr<Fetch> StartFetch(const Post& post, const std::string& url, FetchEvents events);

// Whether installing is switched on here. On Windows and macOS only with UNIAPI_UPDATER_TRY=1 in
// the environment (the test sets it), until tests/updater has passed there.
bool InstallsHere();

// The running program's file (UTF-8), by the name it was started from; "" where it can't be told, or
// where another file has taken that name since.
std::string RunningProgram();
// Whether someone else keeps the programs in that place up to date (/usr, a Flatpak...).
bool ManagedPlace(const std::string& program);

// Starts the program once this process has ended, with the arguments and the environment this one
// was started with. False: it couldn't be arranged.
bool StartAfterExit(const std::string& program);

}  // namespace uniapi::updater
