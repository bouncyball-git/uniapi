// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The remote: a volume, set in the app's window and in any browser on the local network that was
// shown the code: a phone scans the QR code in the window. Both are the same page,
// web/index.html; what only the window may do (switching the remote on, a new code) isn't among
// the names a browser may use.

#include <uniapi/remote.hpp>
#include <uniapi/uniapi.hpp>

#include <algorithm>

UNIAPI_ASSETS(remote_example_web);

using uniapi::json;

int main() {
    uniapi::AppOptions options;
    options.title = "uniapi remote";
    options.width = 460;
    options.height = 720;
    uniapi::App app(options);
    app.serve(remote_example_web);

    uniapi::RemoteOptions remoteOptions;
    remoteOptions.hint = "The code is in the app's window on its computer.";
    remoteOptions.allow = {"volume", "setVolume"};
    remoteOptions.remember = "remote";
    uniapi::Remote remote(app, remoteOptions);

    // What every page may use.
    double volume = 0.5;
    app.expose("volume", [&] { return volume; });
    app.expose("setVolume", [&](double value) {
        volume = std::clamp(value, 0.0, 1.0);
        // To every page but the one that set it, which shows it already.
        if (app.sender() != &app) app.emit("volume", volume);
        for (uniapi::Window* window : app.windows()) {
            if (window != app.sender()) window->emit("volume", volume);
        }
    });

    // The window's own.
    const auto state = [&] {
        json browsers = json::array();
        for (const uniapi::RemoteBrowser& browser : remote.browsers()) browsers.push_back(browser.address);
        return json{{"on", remote.running()}, {"urls", remote.urls()}, {"code", remote.code()}, {"qr", remote.qr()}, {"browsers", browsers}};
    };
    app.expose("remote", state);
    app.expose("remote.switch", [&](bool on) {  // throws if the port is taken: the page's call is rejected
        if (on) remote.start(); else remote.stop();
    });
    app.expose("remote.newCode", [&] { remote.newCode(); });
    remote.onChange = [&] { app.emit("remote", state()); };
    if (remote.wasOn()) {
        try {
            remote.start();
        } catch (const std::exception&) {}  // the window shows it off
    }

    app.navigate("/index.html");
    return app.run();
}
