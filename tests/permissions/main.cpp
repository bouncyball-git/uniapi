// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The permissions test: App::allow. What pages may use without a rule, with one, with several
// that fit, and without one when others have theirs; calls, events and sinks; a refused call's
// binary data given back; rules replaced; a further window. And the ways round it: a page that
// changes its address (history.pushState), that writes itself anew under it (document.open), that
// comes Back to it, and other spellings of a page's address. Exits with 0 when every check passes.
//
//   uniapi_permissions_test                      keeps the window open with the results
//   uniapi_permissions_test --exit               closes when done, without taking focus (ctest)
//   uniapi_permissions_test --no-shared-memory   sinks and binary data uploaded

#include <uniapi/coro.hpp>
#include <uniapi/uniapi.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

UNIAPI_ASSETS(permissions_web);

namespace {

using uniapi::json;
using namespace std::chrono_literals;

struct Test {
    uniapi::App& app;
    bool keepOpen;
    int passed = 0, failed = 0;
    std::string lines = {};
    int connects = 0;       // the main window's pages
    std::string connected = {};  // the latest's title
    int events = 0, dataEvents = 0, puts = 0, dataPuts = 0;

    void Check(const std::string& name, bool ok, const std::string& detail = {}) {
        ok ? ++passed : ++failed;
        const std::string line = std::string(ok ? "  pass  " : "  FAIL  ") + name + (ok || detail.empty() ? "" : ": " + detail);
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        lines += line + "\n";
    }
    uniapi::Task<bool> WaitFor(std::function<bool()> done, std::chrono::milliseconds timeout = 5s) {
        const auto start = std::chrono::steady_clock::now();
        while (!done()) {
            if (std::chrono::steady_clock::now() - start > timeout) co_return false;
            co_await app.sleep(10ms);
        }
        co_return true;
    }
    uniapi::Task<bool> Open(std::string address) {
        const int before = connects;
        app.navigate(address);
        co_return co_await WaitFor([&] { return connects > before; });
    }
    // What the page's function answers; null if it fails.
    uniapi::Task<json> Ask(uniapi::Window& window, std::string function, json args = json::array()) {
        const uniapi::Result r = co_await window.callAsync(function, std::move(args));
        co_return r.ok ? r.value : json({{"failed", r.error}});
    }
    // The page's call of a C++ function: its value, or its error as text.
    uniapi::Task<json> Call(uniapi::Window& window, std::string name) {
        const json r = co_await Ask(window, "call", {name});
        co_return r.contains("value") ? r["value"] : json(r.value("error", r.dump()));
    }
    uniapi::Task<json> Call(std::string name) { co_return co_await Call(app, std::move(name)); }
    static std::string Refused(const std::string& page, const std::string& name) {
        return json(page).dump() + " may not call " + json(name).dump();
    }

    bool Throws(std::string page, std::vector<std::string> names) {
        try {
            app.allow(std::move(page), std::move(names));
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    }

    uniapi::Task<> Run() {
        json r;
        Check("the first page connects", co_await Open("/none.html"));
        r = co_await Call("secret");
        Check("without a rule every page may call everything", r == "secret", r.dump());

        Check("a page must start with '/', a '*' stands at the end only",
              Throws("help.html", {"*"}) && Throws("", {"*"}) && Throws("/a*b", {"*"}) && Throws("/a.html", {"a*b"}) &&
                  Throws("/a.html", {""}));
        r = co_await Call("secret");
        Check("a refused rule changes nothing", r == "secret", r.dump());

        app.allow("/", {"*"});  // "/index.html"
        app.allow("/limited/*", {"open", "data.*"});
        app.allow("/limited/own.html", {"own"});
        app.allow("/disk/*", {"open"});
        app.allow("/disk/closed.html", {});

        r = co_await Call("open");
        Check("with rules, a page without one may call nothing, from its next call on", r == Refused("/none.html", "open"), r.dump());

        co_await Open("/index.html");
        r = co_await Call("secret");
        Check("\"*\": everything", r == "secret", r.dump());
        r = co_await Call("nosuch");
        Check("...a function that isn't there still says so", r == "there is no C++ function named \"nosuch\"", r.dump());
        co_await Ask(app, "emit", {"event"});
        r = co_await Ask(app, "put", {"pixels"});
        Check("...events and sinks too", r == true && co_await WaitFor([&] { return events == 1 && puts == 1; }),
              r.dump() + " " + std::to_string(events) + " " + std::to_string(puts));

        co_await Open("/limited/a.html?x=1#y");
        r = co_await Call("open");
        Check("a page may call what its rule lists (with ? and # in its address)", r == "open", r.dump());
        r = co_await Call("data.load");
        Check("...and what \"data.*\" covers", r == "data.load", r.dump());
        r = co_await Call("secret");
        Check("...and nothing else", r == Refused("/limited/a.html", "secret"), r.dump());
        r = co_await Call("nosuch");
        Check("...told the same way whether or not it exists", r == Refused("/limited/a.html", "nosuch"), r.dump());
        r = co_await Call("data");
        Check("\"data.*\" isn't \"data\"", r == Refused("/limited/a.html", "data"), r.dump());
        co_await Ask(app, "emit", {"event"});
        co_await Ask(app, "emit", {"data.event"});  // after it: once here, the other was too
        Check("an event it may not send is ignored, one it may arrives", co_await WaitFor([&] { return dataEvents == 1; }) && events == 1,
              std::to_string(events) + " " + std::to_string(dataEvents));
        r = co_await Ask(app, "put", {"pixels"});
        Check("a sink it may not use isn't there", r == false && puts == 1, r.dump());
        r = co_await Ask(app, "put", {"data.pixels"});
        Check("...one it may is", r == true && co_await WaitFor([&] { return dataPuts == 1; }), r.dump());
        // As much shared memory still in use after a refused call as after one that was answered.
        auto inUse = [&] {
            const uniapi::TransferPool pool = app.transferPool();
            return json::array({pool.pageHolds, pool.regions - pool.freeRegions});
        };
        co_await Ask(app, "callWithBytes", {"data.bytes", 4 << 20});
        co_await app.sleep(100ms);
        const json answered = inUse();
        json refused;
        for (int i = 0; i < 3; ++i) refused = co_await Ask(app, "callWithBytes", {"secretBytes", 4 << 20});
        Check("a call with binary data is refused as well", refused.value("error", "") == Refused("/limited/a.html", "secretBytes"),
              refused.dump());
        co_await app.sleep(100ms);
        Check("...its memory given back", inUse() == answered, inUse().dump() + ", answered " + answered.dump());

        co_await Open("/limited/own.html");
        // One co_await a statement: MSVC 19.44 fails (C1001) on several in a braced list.
        r = json::array();
        r.push_back(co_await Call("own"));
        r.push_back(co_await Call("open"));
        Check("of the rules that fit, the most specific counts alone",
              r == json::array({"own", Refused("/limited/own.html", "open")}), r.dump());

        // --- Round it ---
        co_await Open("/limited/a.html");
        r = co_await Ask(app, "pretend", {"/index.html"});
        const bool moved = r == "/index.html";
        r = json::array();
        r.push_back(co_await Call("secret"));
        r.push_back(co_await Call("open"));
        Check("a page that changes its address (pushState) keeps its own rights",
              moved && r == json::array({Refused("/limited/a.html", "secret"), "open"}), r.dump());
        co_await Ask(app, "go", {"/limited/own.html"});
        co_await WaitFor([&] { return connected == "own"; });
        int before = connects;
        co_await Ask(app, "back");
        const bool again = co_await WaitFor([&] { return connects > before; });
        r = co_await Call("secret");
        Check("Back to the address it made up: the real page there is loaded and connects",
              again && connected == "index" && r == "secret", connected + " " + r.dump());

        co_await Open("/limited/a.html");
        co_await Ask(app, "rewrite", {"/index.html"});
        co_await app.sleep(300ms);
        const json where = co_await Ask(app, "where");
        const bool rewritten = where == "rewritten /index.html";
        r = co_await Call("secret");
        Check("a page that writes itself anew under another address (document.open) too",
              rewritten && r == Refused("/limited/a.html", "secret"), where.dump() + " " + r.dump());

        co_await Open("/limited/a.html");
        co_await Ask(app, "go", {"/limited/own.html"});
        co_await WaitFor([&] { return connected == "own"; });
        before = connects;
        co_await Ask(app, "back");
        const bool reconnected = co_await WaitFor([&] { return connects > before; });
        r = co_await Call("open");
        Check("Back to a page: it connects again, with its own rights", reconnected && connected == "a" && r == "open",
              connected + " " + r.dump());

        co_await Open("/limited/%6fwn.html");
        r = json::array();
        r.push_back(co_await Call("own"));
        r.push_back(co_await Call("open"));
        Check("an encoded address is the page it stands for", r == json::array({"own", Refused("/limited/own.html", "open")}), r.dump());

        co_await Open("/disk/a.html");
        r = co_await Call("open");
        Check("a page from disk (serveDirectory) has its rule", r == "open", r.dump());
        co_await Open("/disk/closed.html");
        r = co_await Call("open");
        Check("an empty rule: nothing", r == Refused("/disk/closed.html", "open"), r.dump());
        // Served by the disk, if at all, under a name that isn't the file's: no rights.
        for (const char* address : {"/disk//closed.html", "//disk/closed.html", "/disk/CLOSED.html"}) {
            const int seen = connects;
            app.navigate(address);
            if (!co_await WaitFor([&] { return connects > seen; }, 1500ms)) continue;  // not served
            r = co_await Call("open");
            Check(std::string("another spelling of its address (") + address + ") doesn't get round it", r == "this page may not call \"open\"",
                  r.dump());
        }

        // --- A further window, rules replaced ---
        co_await Open("/index.html");
        uniapi::WindowOptions options;
        options.title = "uniapi permissions test: further window";
        options.width = 400;
        options.height = 200;
        options.activate = keepOpen;
        uniapi::Window& other = app.openWindow(options);
        bool otherConnected = false;
        other.onConnect = [&](const std::string&) { otherConnected = true; };
        other.expose("secretOfItsWindow", [] { return "secret"; });
        other.navigate("/limited/a.html");
        co_await WaitFor([&] { return otherConnected; });
        r = json::array();
        r.push_back(co_await Call(other, "open"));
        r.push_back(co_await Call(other, "secret"));
        r.push_back(co_await Call(other, "secretOfItsWindow"));
        Check("a further window's page has its page's rights",
              r == json::array({"open", Refused("/limited/a.html", "secret"), Refused("/limited/a.html", "secretOfItsWindow")}), r.dump());
        r = co_await Call("secret");
        Check("...the main window's page its own", r == "secret", r.dump());

        std::thread([this] { app.allow("/limited/*", {"secret"}); }).join();
        co_await app.sleep(50ms);
        r = json::array();
        r.push_back(co_await Call(other, "open"));
        r.push_back(co_await Call(other, "secret"));
        Check("a rule given again replaces the one before (from any thread)",
              r == json::array({Refused("/limited/a.html", "open"), "secret"}), r.dump());
        other.close();

        std::printf("\npermissions (%s): %d passed, %d failed\n", app.sharedMemory() ? "shared memory" : "uploads", passed, failed);
        std::fflush(stdout);
        if (!keepOpen) {
            app.quit();
            co_return;
        }
        co_await Ask(app, "show", json::array({lines}));
    }
};

}  // namespace

int main() {
    bool keepOpen = true, shared = true;
    for (const std::string& argument : uniapi::arguments()) {
        if (argument == "--exit") {
            keepOpen = false;
        } else if (argument == "--no-shared-memory") {
            shared = false;
        } else {
            std::printf("unknown option %s\nusage: uniapi_permissions_test [--exit] [--no-shared-memory]\n", argument.c_str());
            return 2;
        }
    }
    // Pages from disk: the "none" page's content under a folder of this run's own.
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("uniapi_permissions_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder / "disk", error);
    for (const char* name : {"a.html", "closed.html"}) {
        std::ofstream(folder / "disk" / name) << "<!doctype html><title>disk</title><div id=log></div>"
            "<script src=\"/uniapi/uniapi.js\"></script><script src=\"/page.js\"></script>";
    }

    int result = 1;
    {
        uniapi::AppOptions options;
        options.title = "uniapi permissions test";
        options.width = 640;
        options.height = 480;
        options.activate = keepOpen;
        options.sharedMemory = shared;
        uniapi::App app(options);
        app.serve(permissions_web);
        const auto served = folder.u8string();  // (char8_t in C++20)
        app.serveDirectory(std::string(served.begin(), served.end()));
        Test test{app, keepOpen};
        for (const char* name : {"secret", "open", "own", "data", "data.load"}) {
            app.expose(name, [name = std::string(name)] { return name; });
        }
        for (const char* name : {"secretBytes", "data.bytes"}) {
            app.expose(name, [](uniapi::Bytes data) { return data.size(); });
        }
        app.on("event", [&](const json&) { ++test.events; });
        app.on("data.event", [&](const json&) { ++test.dataEvents; });
        for (auto [name, count] : {std::pair{"pixels", &test.puts}, std::pair{"data.pixels", &test.dataPuts}}) {
            uniapi::Sink& sink = app.sink(name, 4096, 2);
            sink.onData = [&sink, count = count](const uniapi::Sink::Slot& slot, const json&) {
                if (slot.size == 1 && slot.data[0] == 7) ++*count;
                sink.release(slot);
            };
        }

        app.onConnect = [&](const std::string& page) {
            ++test.connects;
            test.connected = page;
        };
        app.post([&] { test.Run(); });  // a Task runs at once, to its first co_await
        int ticks = 0;
        app.every(80s, [&] {
            if (ticks++ == 0 || keepOpen) return;  // the first call comes at once
            ++test.failed;
            std::printf("the test didn't finish within 80 s\n");
            app.quit();
        });
        app.run();
        result = test.failed == 0 && test.passed > 0 ? 0 : 1;
    }
    std::filesystem::remove_all(folder, error);
    return result;
}
