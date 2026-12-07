// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// uniapi latency: how long messages take between C++ and the page, and how long C++'s answer to
// a click takes to come back. Not a test with a verdict: a measure to run by hand (or with
// --exit for the first part only), on a machine and a WebView2 you want to know about.
//
//   1. Messages (runs by itself): the page calls C++ 100 times, idle, with the page busy (10 ms
//      of work every frame) and with C++ busy (8 ms of work every 33 ms on its thread), and
//      shows how long each way takes (on a clock synced to C++'s) and the round trip.
//   2. After a click (by hand): each click on the pad calls C++; the time from the click (the
//      input event's own time) until the answer is back. Clicks alternate between changing the
//      screen and not; "Animate the page" adds an animation every frame.
//   3. Binary data (--binary, by itself): values from 16 B to 768 MiB each way, as a call's
//      binary argument and answer (through the window's transfer pool where the page has shared
//      memory: copied once, or not at all from app.sharedBuffer / App::sharedBytes; without it
//      an upload and a download), and through a sink's slot (page to C++) and a stream's (C++ to
//      page), the sender copying the value in (made elsewhere) or not (made there); how long a
//      slot takes to be made and reach the page; on Windows the web engine's browser process's
//      growth (its private memory, every 10 ms).
//
//   uniapi_latency                          parts 1 and 2, results on the page and in the console
//   uniapi_latency --exit                   the first part only, printed; then it closes
//   uniapi_latency --binary                 the third part only, printed; then it closes
//   uniapi_latency --keep-defer             Chromium's deferral of tasks after an input kept
//                                           (AppOptions::deferTasksAfterInput), to compare
//   uniapi_latency --browser-arguments=...  extra switches for the web engine (Windows)
//
// The results print to the console when it is started from one (stdout).

#include <uniapi/uniapi.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../browser_memory.hpp"  // (last: it brings windows.h)

UNIAPI_ASSETS(latency_web);

int main() {
    bool exitAfter = false;
    bool binary = false;
    uniapi::AppOptions options;
    options.title = "uniapi latency";
    options.width = 720;
    options.height = 760;
    for (const std::string& argument : uniapi::arguments()) {
        if (argument == "--exit") {
            exitAfter = true;
            options.activate = false;  // unattended: don't take keyboard focus
        } else if (argument == "--binary") {
            binary = exitAfter = true;
            options.activate = false;
        } else if (argument == "--keep-defer") {
            options.deferTasksAfterInput = true;
        } else if (argument.rfind("--browser-arguments=", 0) == 0) {
            options.browserArguments = argument.substr(20);
        } else {
            std::printf("unknown option %s\nusage: uniapi_latency [--exit] [--binary] [--keep-defer] [--browser-arguments=...]\n",
                        argument.c_str());
            return 2;
        }
    }
    uniapi::App app(options);
    app.serve(latency_web);

    const auto start = std::chrono::steady_clock::now();
    const auto now = [start] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    // C++'s clock when the call arrives: the first thing its handler does.
    app.expose("arrive", [now]() { return now(); });
    // How this run is set up, for the page to show.
    app.expose("setup", [&]() {
        return uniapi::json{{"exit", exitAfter},
                            {"binary", binary},
                            {"deferTasksAfterInput", options.deferTasksAfterInput},
                            {"browserArguments", options.browserArguments},
                            {"sharedMemory", app.sharedMemory()}};
    });
    // C++ busy: `ms` of work every 33 ms on its thread (0: none).
    double busyMs = 0;
    app.expose("setBusy", [&busyMs](double ms) {
        busyMs = ms;
        return true;
    });
    app.every(std::chrono::milliseconds(33), [&busyMs, now] {
        const double until = now() + busyMs;
        while (now() < until) {
        }
    });
    app.expose("print", [](const std::string& text) {
        std::printf("%s\n", text.c_str());
        std::fflush(stdout);
        return true;
    });
    // 3. Binary data. A call's binary argument: its size back.
    app.expose("take", [](const uniapi::Bytes& bytes) { return double(bytes.size()); });
    // A call's binary answer: made beforehand (prepare) and copied once when sent (into the
    // transfer pool, or downloaded), or made in the pool (makeShared: not written, as a stream's
    // slot "in place").
    app.expose("makeShared", [&app](double n) { return app.sharedBytes(size_t(n)).bytes(); });
    std::map<size_t, uniapi::Bytes> made;
    std::vector<uint8_t> source;  // what sendStream copies from (copy: true)
    app.expose("prepare", [&made, &source](double n) {
        const size_t size = size_t(n);
        if (!made.count(size)) made[size] = uniapi::Bytes(std::vector<uint8_t>(size, 7));
        if (source.size() < size) source.assign(size, 9);
        return true;
    });
    app.expose("make", [&made](double n) { return made.at(size_t(n)); });
    app.expose("forget", [&made, &source] {
        made.clear();
        source = std::vector<uint8_t>();
        return true;
    });
    // Page to C++ through shared memory: the "bin" sink, one slot of n bytes; each slot that
    // arrives is let go at once and answered with a "got" event.
    uniapi::Sink* sink = nullptr;
    app.expose("makeSink", [&app, &sink](double n) {
        sink = &app.sink("bin", size_t(n), 1);
        sink->onData = [&app, &sink](const uniapi::Sink::Slot& slot, const uniapi::json&) {
            const size_t size = slot.size;
            sink->release(slot);
            app.emit("got", double(size));
        };
        return true;
    });
    // C++ to page through shared memory: the "binout" stream, two slots of n bytes; sendStream
    // publishes n bytes, copied in from `source` (copy) or as the slot holds them (made there).
    uniapi::Stream* stream = nullptr;
    app.expose("makeStream", [&app, &stream](double n) {
        stream = &app.stream("binout", size_t(n), 2);
        return true;
    });
    app.expose("sendStream", [&stream, &source](double n, bool copy) {
        uniapi::Stream::Slot slot;
        if (!stream || !stream->acquire(slot)) return false;
        const size_t size = size_t(n);
        if (copy) std::memcpy(slot.data, source.data(), size);
        return stream->publish(slot, size, uniapi::json{{"n", n}});
    });
#ifdef _WIN32
    BrowserMemory browser;
    app.expose("memMark", [&browser] { return uniapi::json(browser.Mark()); });
    app.expose("memPeak", [&browser] { return uniapi::json(browser.Peak()); });
#else
    app.expose("memMark", [] { return uniapi::json(nullptr); });
    app.expose("memPeak", [] { return uniapi::json(nullptr); });
#endif
    app.expose("done", [&app, exitAfter]() {
        if (exitAfter) app.quit();
        return exitAfter;
    });

    app.navigate("/index.html");
    return app.run();
}
