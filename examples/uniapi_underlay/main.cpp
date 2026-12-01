// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// A native layer under the page (Window::setUnderlay): the program draws a moving picture itself,
// on the GPU (Direct3D 11 on Windows, Metal on macOS, OpenGL on Linux: layer_*.cpp), and the page,
// transparent but for its controls, lies over it. Nothing goes through the page: the system puts
// the two together.
//
// What the page calls: underlay(on) -> whether it's set; drawing(on); status() -> {frames, api,
// width, height}.

#include "layer.hpp"

#include <uniapi/uniapi.hpp>

#include <cstdio>
#include <string>

UNIAPI_ASSETS(underlay_web);

int main() {
    uniapi::AppOptions options;
    options.title = "uniapi underlay";
    options.width = 960;
    options.height = 600;
    options.minWidth = 420;
    options.minHeight = 300;
    options.backgroundColor = "#202428";  // what shows where the page and the layer have nothing
    uniapi::App app(options);
    app.serve(underlay_web);

    std::string error;
    std::unique_ptr<NativeLayer> layer = MakeNativeLayer(error);
    if (!layer) std::fprintf(stderr, "uniapi_underlay: no native layer: %s\n", error.c_str());

    int width = 0, height = 0;
    app.onUnderlayResized = [&](int w, int h) {
        width = w;
        height = h;
        if (layer) layer->resize(w, h);
    };
    app.expose("underlay", [&](bool on) {
        if (!layer) return false;
        return app.setUnderlay(on ? layer->native() : nullptr) && on;
    });
    app.expose("drawing", [&](bool on) {
        if (layer) layer->setRunning(on);
    });
    app.expose("status", [&] {
        return uniapi::json{{"frames", layer ? layer->frames() : 0},
                            {"api", layer ? layer->api() : "none: " + error},
                            {"width", width},
                            {"height", height}};
    });

    if (layer && !app.setUnderlay(layer->native())) {
        std::fprintf(stderr, "uniapi_underlay: this platform doesn't take the layer\n");
    }
    app.navigate("/index.html");
    const int result = app.run();
    app.setUnderlay(nullptr);
    return result;
}
