// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What an optional part needs to bring a window of its own kind: uniapi_remote, whose windows are
// browsers' pages (remote/remote.cpp). On the UI thread. Defined in app.cpp.

#include "core/backend.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace uniapi::detail {

// A further window (App::openWindow) whose native one `open` makes, for a page outside this program:
// Window::remote() is true, and the page may use only `names` (as App::allow's: a '*' at the end),
// besides what App::allow says. It is the App's and goes once its onClosed event came.
Window& AttachWindow(App& app, const std::vector<std::string>& names,
                     const std::function<std::unique_ptr<BackendWindow>(BackendEvents)>& open);

// The app's file, or the library's (/uniapi/...), at a decoded path; 404 if there is none.
void ServeFile(App& app, const std::string& path, Response& response);

const AppOptions& OptionsOf(const App& app);

}  // namespace uniapi::detail
