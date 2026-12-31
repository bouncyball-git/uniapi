// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The drop test (Linux): files dragged onto a window with a mouse, from another program. They must
// reach onFileDrop once, at the drop: not while they are still over the window, and not when they
// are let go elsewhere. Then text, which isn't files.
//
//   uniapi_drop_test
//
// It needs a mouse of its own, so everything runs on a hidden X screen (Xvfb), moved by xdotool:
// nothing appears, and the person's mouse stays theirs. Without those two programs it is
// inconclusive (exit code 3, which ctest counts as skipped). Wayland can't be had that way: there
// drops are looked at by hand (uniapi_desktop_test without --exit).

#include <uniapi/uniapi.hpp>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

UNIAPI_ASSETS(drop_web);

extern "C" void drop_source(const char* title, const char* uris);  // drop/source.c

namespace {

using namespace std::chrono_literals;

constexpr char kTitle[] = "uniapi drop test";
constexpr char kSource[] = "uniapi drop source";
// Names as people have them: a space, and a letter that isn't ASCII. (No such files: only the names travel.)
constexpr char kUris[] = "file:///uniapi-drop/with%20space.txt\r\nfile:///uniapi-drop/Gr%C3%B6%C3%9Fe%20%C3%B6.txt\r\n";
const std::vector<std::string> kPaths = {"/uniapi-drop/with space.txt", "/uniapi-drop/Größe ö.txt"};

struct Drop {
    std::vector<std::string> paths;
    int x, y;
};

std::string Text(const std::vector<Drop>& drops) {
    std::string text;
    for (const Drop& drop : drops) {
        text += (text.empty() ? "" : "; ") + std::to_string(drop.x) + "," + std::to_string(drop.y) + ":";
        for (const std::string& path : drop.paths) text += " [" + path + "]";
    }
    return text.empty() ? "nothing" : text;
}

bool Mouse(const std::string& what) { return std::system(("xdotool " + what + " >/dev/null").c_str()) == 0; }

// The test itself, on the hidden screen.
int Inside() {
    uniapi::AppOptions options;
    options.title = kTitle;
    options.width = 460;
    options.height = 300;
    uniapi::App app(options);
    app.serve(drop_web);

    std::mutex mutex;
    std::vector<Drop> drops;  // since the last Take
    app.onFileDrop = [&](const std::vector<std::string>& paths, int x, int y) {
        std::lock_guard lock(mutex);
        drops.push_back({paths, x, y});
    };
    std::atomic<int> over{0};
    app.on("dragover", [&](const uniapi::json&) { ++over; });
    std::atomic<bool> connected{false};
    app.onConnect = [&](const std::string&) { connected = true; };

    const pid_t source = fork();
    if (source == 0) {
        execl("/proc/self/exe", "uniapi_drop_test", "--source", nullptr);
        _exit(127);
    }

    int failed = 0;
    auto check = [&](const std::string& name, bool ok, const std::vector<Drop>& got) {
        if (!ok) ++failed;
        std::printf("%s%s  (%s)\n", ok ? "  pass  " : "  FAIL  ", name.c_str(), Text(got).c_str());
        std::fflush(stdout);
    };
    auto take = [&](std::chrono::milliseconds wait) {  // what was dropped; waits for the first, and a little for one too many
        const auto end = std::chrono::steady_clock::now() + wait;
        for (;;) {
            {
                std::lock_guard lock(mutex);
                if (!drops.empty()) break;
            }
            if (std::chrono::steady_clock::now() > end) break;
            std::this_thread::sleep_for(20ms);
        }
        std::this_thread::sleep_for(300ms);
        std::lock_guard lock(mutex);
        return std::exchange(drops, {});
    };
    // Takes hold of the source at (x, 75) and moves over the window, as a hand does: in steps.
    auto drag = [&](int x) {
        over = 0;
        Mouse("mousemove " + std::to_string(x) + " 75 mousedown 1");
        for (int at : {x - 15, x - 40, 600, 520, 430, 340, 270, 260, 250, 240}) {
            Mouse("mousemove " + std::to_string(at) + " 160");
            std::this_thread::sleep_for(40ms);
        }
        // GTK 3 takes a drop only once the page has had the drag. (GTK 4 doesn't show the page files.)
        for (int i = 0; i < 100 && over == 0; ++i) std::this_thread::sleep_for(20ms);
        Mouse("mousemove 230 160");
        std::this_thread::sleep_for(500ms);
    };
    auto letGo = [&](int x, int y) {
        Mouse("mousemove " + std::to_string(x) + " " + std::to_string(y));
        std::this_thread::sleep_for(150ms);
        Mouse("mouseup 1");
    };
    auto right = [](const std::vector<Drop>& got) { return got.size() == 1 && got[0].paths == kPaths; };

    std::thread hand([&] {
        for (int i = 0; i < 500 && !connected; ++i) std::this_thread::sleep_for(20ms);
        const std::string search = "search --sync --onlyvisible --name '^";
        if (!connected || !Mouse(search + kTitle + "$' windowmove 0 0") || !Mouse(search + kSource + "$' windowmove 650 0")) {
            check("the windows are there", false, {});
            app.post([&] { app.quit(); });
            return;
        }
        std::this_thread::sleep_for(500ms);
        constexpr int kFiles = 725, kText = 875;

        drag(kFiles);
        std::vector<Drop> got = take(0ms);
        check("files over the window: nothing is reported yet", got.empty(), got);
        letGo(200, 150);
        const std::vector<Drop> first = take(5s);
        check("let go: both paths, once", right(first), first);

        drag(kFiles);
        got = take(0ms);
        check("a second drag over the window: nothing is reported yet", got.empty(), got);
        letGo(240, 180);
        got = take(5s);
        check("let go 40 to the right and 30 further down: reported there",
              right(got) && right(first) && got[0].x - first[0].x == 40 && got[0].y - first[0].y == 30, got);

        drag(kFiles);
        letGo(600, 600);
        got = take(1s);
        check("files taken over the window and let go elsewhere: nothing", got.empty(), got);

        drag(kText);
        letGo(200, 150);
        got = take(1s);
        check("text let go on the window: nothing", got.empty(), got);

        drag(kFiles);
        letGo(200, 150);
        got = take(5s);
        check("files again after that: both paths, once", right(got), got);
        app.post([&] { app.quit(); });
    });
    app.navigate("/index.html");
    app.run();
    hand.join();
    kill(source, SIGKILL);
    waitpid(source, nullptr, 0);
    if (failed > 0) {
        std::printf("\ndrop: %d check(s) failed\n", failed);
        return 1;
    }
    std::printf("\ndrop: all checks passed\n");
    return 0;
}

int Inconclusive(const char* why) {
    std::printf("drop: inconclusive, %s\n", why);
    return 3;
}

}  // namespace

int main() {
    const std::vector<std::string> arguments = uniapi::arguments();
    const std::string what = arguments.empty() ? "" : arguments[0];
    if (what == "--source") drop_source(kSource, kUris);  // doesn't return
    if (what == "--inside") return Inside();

    if (std::system("command -v Xvfb >/dev/null && command -v xdotool >/dev/null") != 0) return Inconclusive("it needs Xvfb and xdotool");
    // The shell says its number and becomes Xvfb, which then says its screen's.
    FILE* screen = popen("echo $$; exec Xvfb -displayfd 1 -screen 0 1000x700x24 -nolisten tcp 2>/dev/null", "r");
    int pid = 0, display = -1;
    if (!screen || std::fscanf(screen, "%d %d", &pid, &display) != 2) return Inconclusive("Xvfb didn't start");
    setenv("DISPLAY", (":" + std::to_string(display)).c_str(), 1);
    setenv("GDK_BACKEND", "x11", 1);
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("XAUTHORITY");
    int status = -1;
    const pid_t inside = fork();
    if (inside == 0) {
        execl("/proc/self/exe", "uniapi_drop_test", "--inside", nullptr);
        _exit(127);
    }
    waitpid(inside, &status, 0);
    kill(pid, SIGTERM);
    pclose(screen);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
