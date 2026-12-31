// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// The underlay test's platform part: a native layer of one solid colour, and a window's pixels as
// the system shows them (the layer and the page put together).

#include <memory>
#include <string>

struct Rgb {
    int r = 0, g = 0, b = 0;
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

class Surface {
public:
    virtual ~Surface() = default;
    virtual void* native() = 0;      // what Window::setUnderlay takes
    virtual void* notALayer() = 0;   // a platform object of another kind (refused)
    virtual void resize(int width, int height) = 0;  // physical pixels; filled with its colour again
};

std::unique_ptr<Surface> MakeSurface(Rgb colour, std::string& error);

// Whether this platform can read a window's pixels back (not Linux: Wayland lets no app read the
// screen); without it the checks of pixels are reported as not checked.
bool CanReadPixels();

// The pixel at (x, y), fractions of the page area of the window titled `title`, as on screen.
Rgb ReadPixel(const std::string& title, double x, double y);

#ifdef __linux__
// The assertions GTK and GLib have reported since the first MakeSurface ("" if none): a widget
// used after it was gone, say.
std::string FailedAssertions();
#endif
