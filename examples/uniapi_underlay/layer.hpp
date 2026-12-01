// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// The example's native drawing, one implementation a platform: layer_windows.cpp (Direct3D 11),
// layer_macos.mm (Metal), layer_linux.cpp (OpenGL in a GtkGLArea). Each draws the same moving
// picture: a slowly changing background with bars sliding across it, so the layer is plainly
// alive under the page.

#include <memory>
#include <string>

class NativeLayer {
public:
    virtual ~NativeLayer() = default;
    // The object Window::setUnderlay takes: IDXGISwapChain1*, CALayer* or GtkWidget*.
    virtual void* native() = 0;
    // The page area in physical pixels (Window::onUnderlayResized). UI thread.
    virtual void resize(int width, int height) = 0;
    // Draws on (true) or stops (false); while stopped the last picture stays. UI thread.
    virtual void setRunning(bool running) = 0;
    // Frames drawn so far, and what draws them (for the page).
    virtual long frames() const = 0;
    virtual std::string api() const = 0;
};

// The platform's layer; nullptr (and why) if it can't be made.
std::unique_ptr<NativeLayer> MakeNativeLayer(std::string& error);
