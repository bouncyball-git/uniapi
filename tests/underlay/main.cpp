// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The underlay test: Window::setUnderlay against a real web view, checked by the window's pixels.
// The page (web/index.html) is opaque on its left half and transparent on its right: the layer
// (one solid colour) must show on the right only, the page's colour on the left, and once the
// layer is taken away the window's backgroundColor on the right. Also: onUnderlayResized gives the
// page area in physical pixels (and again after setSize); an object of the wrong kind is refused;
// a layer can be set again, before run(), and on a further window.
// Exits with 0 when every check passes.
//
//   uniapi_underlay_test          keeps the window open with the results
//   uniapi_underlay_test --exit   closes when done, without taking focus (ctest)
//
// The platform part (Surface: a layer of one colour, and the window's pixels read back where the
// system allows it) is in surface_windows.cpp, surface_macos.mm and surface_linux.cpp.

#include "surface.hpp"

#include <uniapi/coro.hpp>
#include <uniapi/uniapi.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

UNIAPI_ASSETS(underlay_test_web);

namespace {

using uniapi::json;
using namespace std::chrono_literals;

constexpr char kTitle[] = "uniapi underlay test";
const Rgb kLayer{200, 40, 80};       // the layer's colour
const Rgb kPage{16, 64, 255};        // the page's left half (web/index.html)
const Rgb kBackground{16, 32, 48};   // AppOptions::backgroundColor #102030

struct Checks {
    int passed = 0;
    int failed = 0;
    std::vector<std::string> lines;

    void Check(const std::string& name, bool ok, const std::string& detail = {}) {
        ok ? ++passed : ++failed;
        std::string line = std::string(ok ? "  pass  " : "  FAIL  ") + name + (ok || detail.empty() ? "" : ": " + detail);
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        lines.push_back(std::move(line));
    }

    // A check of what the window shows; where pixels can't be read (Linux) it says so instead.
    void Pixel(const std::string& name, Rgb seen, Rgb wanted);
};

uniapi::Task<bool> WaitFor(uniapi::App& app, std::function<bool()> done, std::chrono::milliseconds timeout = 10s) {
    const auto start = std::chrono::steady_clock::now();
    while (!done()) {
        if (std::chrono::steady_clock::now() - start > timeout) co_return false;
        co_await app.sleep(10ms);
    }
    co_return true;
}

bool Near(Rgb a, Rgb b) { return std::abs(a.r - b.r) <= 6 && std::abs(a.g - b.g) <= 6 && std::abs(a.b - b.b) <= 6; }

std::string Text(Rgb c) {
    return "(" + std::to_string(c.r) + ", " + std::to_string(c.g) + ", " + std::to_string(c.b) + ")";
}

void Checks::Pixel(const std::string& name, Rgb seen, Rgb wanted) {
    if (!CanReadPixels()) {
        std::string line = "  ----  " + name + ": not checked (this platform can't read the window's pixels)";
        std::printf("%s\n", line.c_str());
        lines.push_back(std::move(line));
        return;
    }
    Check(name, Near(seen, wanted), Text(seen));
}

}  // namespace

int main() {
    bool keepOpen = true;
    bool finished = false;  // the checks are done: by hand the window stays open
    for (const std::string& argument : uniapi::arguments()) {
        if (argument == "--exit") {
            keepOpen = false;
        } else {
            std::printf("unknown option %s\nusage: uniapi_underlay_test [--exit]\n", argument.c_str());
            return 2;
        }
    }

    uniapi::AppOptions options;
    options.title = kTitle;
    options.width = 480;
    options.height = 300;
    options.backgroundColor = "#102030";
    options.activate = keepOpen;
    options.resizable = true;
    uniapi::App app(options);
    app.serve(underlay_test_web);
    Checks checks;

    std::string error;
    std::unique_ptr<Surface> layer = MakeSurface(kLayer, error);
    if (!layer) {
        std::printf("no layer to test with: %s\n", error.c_str());
        return 1;
    }
    std::vector<std::pair<int, int>> sizes;  // onUnderlayResized, in order
    app.onUnderlayResized = [&](int w, int h) {
        sizes.emplace_back(w, h);
        layer->resize(w, h);
    };
    // Set before run(): kept, and set once the window exists.
    const bool early = app.setUnderlay(layer->native());

    bool started = false;
    auto flow = [&]() -> uniapi::Task<> {
        checks.Check("setUnderlay before run() is taken", early);
        co_await app.sleep(600ms);  // the page drawn, the layer presented

        // 1. Under the page: the layer on the transparent half, the page on the other.
        bool ok = co_await WaitFor(app, [&] { return !sizes.empty(); }, 3s);
        const uniapi::Size page = app.size();
        checks.Check("onUnderlayResized gives the page area in physical pixels",
                     ok && sizes.back().first >= page.width && sizes.back().second >= page.height,
                     ok ? std::to_string(sizes.back().first) + " x " + std::to_string(sizes.back().second) +
                              " for a page of " + std::to_string(page.width) + " x " + std::to_string(page.height)
                        : "never called");
        Rgb right = ReadPixel(kTitle, 0.75, 0.5);
        Rgb left = ReadPixel(kTitle, 0.25, 0.5);
        checks.Pixel("the layer shows where the page is transparent", right, kLayer);
        checks.Pixel("the page covers it where it is opaque", left, kPage);

        // 2. Resized: told the new size, and the layer still fills it.
        const size_t before = sizes.size();
        app.setSize(560, 340);
        ok = co_await WaitFor(app, [&] { return sizes.size() > before && sizes.back() != sizes[before - 1]; }, 3s);
        co_await app.sleep(300ms);
        const uniapi::Size bigger = app.size();
        checks.Check("a resize is reported", ok && sizes.back().first >= bigger.width,
                     ok ? std::to_string(sizes.back().first) + " x " + std::to_string(sizes.back().second) : "not reported");
        right = ReadPixel(kTitle, 0.95, 0.9);
        checks.Pixel("after the resize the layer fills the page area (its far corner)", right, kLayer);

        // 3. Taken away: the window's background shows through the transparent half again.
        checks.Check("setUnderlay(nullptr) takes it away", app.setUnderlay(nullptr));
        co_await app.sleep(300ms);
        right = ReadPixel(kTitle, 0.75, 0.5);
        checks.Pixel("without it the background colour shows again", right, kBackground);

        // 4. The wrong kind of object is refused; the right one can be set again.
        checks.Check("an object that isn't the platform's layer is refused", !app.setUnderlay(layer->notALayer()));
        checks.Check("set again", app.setUnderlay(layer->native()));
        co_await app.sleep(300ms);
        right = ReadPixel(kTitle, 0.75, 0.5);
        checks.Pixel("and shown again", right, kLayer);

        // 5. A further window: a layer of its own.
        const std::string secondTitle = std::string(kTitle) + ": second";
        uniapi::WindowOptions second;
        second.title = secondTitle;
        second.width = 320;
        second.height = 200;
        second.backgroundColor = "#102030";
        second.activate = keepOpen;
        uniapi::Window& window = app.openWindow(second);
        std::unique_ptr<Surface> other = MakeSurface({30, 180, 90}, error);
        int otherSizes = 0;
        window.onUnderlayResized = [&](int w, int h) {
            ++otherSizes;
            if (other) other->resize(w, h);
        };
        window.navigate("/index.html");
        const bool set = other && window.setUnderlay(other->native());
        ok = co_await WaitFor(app, [&] { return window.connected(); }, 5s);
        co_await app.sleep(600ms);
        const Rgb otherRight = ReadPixel(secondTitle, 0.75, 0.5);
        const Rgb mainRight = ReadPixel(kTitle, 0.75, 0.5);
        checks.Check("a further window takes a layer of its own (and is told its size)", set && ok && otherSizes > 0);
        checks.Pixel("it shows there", otherRight, {30, 180, 90});
        checks.Pixel("and the main window keeps its own", mainRight, kLayer);
        window.setUnderlay(nullptr);
        window.close();

        std::printf("\nunderlay: %d passed, %d failed\n", checks.passed, checks.failed);
        std::fflush(stdout);
        app.call("showResults", json::array({checks.lines}));
        finished = true;
        if (!keepOpen) app.quit();
    };

    app.onConnect = [&](const std::string&) {
        if (started) return;
        started = true;
        flow();
    };
    int ticks = 0;
    app.every(60s, [&] {
        if (ticks++ == 0 || finished) return;
        std::printf("the test didn't finish within 60 s\n");
        checks.failed++;
        app.quit();
    });
    app.navigate("/index.html");
    app.run();
    app.setUnderlay(nullptr);
#ifdef __linux__
    // Both windows closed with a layer once set: nothing of theirs was used after it was gone.
    checks.Check("closing the windows used no widget that was gone (no failed GTK assertion)", FailedAssertions().empty(),
                 FailedAssertions());
    std::printf("underlay, after the app ended: %d passed, %d failed\n", checks.passed, checks.failed);
#endif
    return checks.failed == 0 && started ? 0 : 1;
}
