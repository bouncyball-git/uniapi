// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The C API (uniapi/remote.h) over uniapi::Remote.

#include <uniapi/remote.h>
#include <uniapi/remote.hpp>

#include "c/c_internal.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

using uniapi::c_api::Guard;
using uniapi::c_api::GuardVoid;

struct uniapi_remote {
    uniapi_remote(uniapi::App& app, uniapi::RemoteOptions options) : remote(app, std::move(options)) {}
    uniapi::Remote remote;
};

namespace {

// malloc'ed, for uniapi_free.
char* Dup(const std::string& text) {
    char* copy = static_cast<char*>(std::malloc(text.size() + 1));
    if (!copy) throw std::bad_alloc();
    std::memcpy(copy, text.c_str(), text.size() + 1);
    return copy;
}

template <size_t N>
void Fill(char (&out)[N], const std::string& text) {
    const size_t size = std::min(text.size(), N - 1);
    std::memcpy(out, text.data(), size);
    out[size] = 0;
}

const uniapi::Remote& Of(const uniapi_remote* remote) {
    if (!remote) throw std::invalid_argument("no uniapi_remote");
    return remote->remote;
}
uniapi::Remote& Of(uniapi_remote* remote) {
    if (!remote) throw std::invalid_argument("no uniapi_remote");
    return remote->remote;
}

uniapi_window* Handle(uniapi::Window* window) { return reinterpret_cast<uniapi_window*>(window); }

}  // namespace

extern "C" {

void uniapi_remote_options_init(uniapi_remote_options* options) {
    if (!options) return;
    const uniapi::RemoteOptions defaults;
    *options = {};
    options->port = defaults.port;
    options->max_browsers = defaults.maxBrowsers;
}

uniapi_remote* uniapi_remote_new(uniapi_app* app, const uniapi_remote_options* options) {
    return Guard<uniapi_remote*>(nullptr, [&] {
        if (!app) throw std::invalid_argument("uniapi_remote_new: no app");
        uniapi::RemoteOptions o;
        if (options) {
            o.port = options->port;
            if (options->name) o.name = options->name;
            if (options->hint) o.hint = options->hint;
            if (options->page) o.page = options->page;
            for (int i = 0; i < options->allow_count && options->allow; ++i) {
                if (options->allow[i]) o.allow.push_back(options->allow[i]);
            }
            if (options->remember) o.remember = options->remember;
            if (options->address) o.address = options->address;
            o.anyNetwork = options->any_network != 0;
            o.maxBrowsers = options->max_browsers;
        }
        return new uniapi_remote(app->app, std::move(o));
    });
}

void uniapi_remote_free(uniapi_remote* remote) { delete remote; }

int uniapi_remote_start(uniapi_remote* remote) {
    return Guard(0, [&] {
        Of(remote).start();
        return 1;
    });
}
void uniapi_remote_stop(uniapi_remote* remote) {
    GuardVoid([&] { Of(remote).stop(); });
}
int uniapi_remote_running(const uniapi_remote* remote) {
    return Guard(0, [&] { return Of(remote).running() ? 1 : 0; });
}
int uniapi_remote_was_on(const uniapi_remote* remote) {
    return Guard(0, [&] { return Of(remote).wasOn() ? 1 : 0; });
}
int uniapi_remote_port(const uniapi_remote* remote) {
    return Guard(0, [&] { return Of(remote).port(); });
}
int uniapi_remote_set_port(uniapi_remote* remote, int port) {
    return Guard(0, [&] {
        Of(remote).setPort(port);
        return 1;
    });
}
void uniapi_remote_new_code(uniapi_remote* remote) {
    GuardVoid([&] { Of(remote).newCode(); });
}

char* uniapi_remote_code(const uniapi_remote* remote) {
    return Guard<char*>(nullptr, [&] { return Dup(Of(remote).code()); });
}
char** uniapi_remote_urls(const uniapi_remote* remote) {
    return Guard<char**>(nullptr, [&] {
        const std::vector<std::string> urls = Of(remote).urls();
        auto** list = static_cast<char**>(std::calloc(urls.size() + 1, sizeof(char*)));  // NULL-terminated
        if (!list) throw std::bad_alloc();
        try {
            for (size_t i = 0; i < urls.size(); ++i) list[i] = Dup(urls[i]);
        } catch (...) {
            uniapi_free_list(list);
            throw;
        }
        return list;
    });
}
char* uniapi_remote_link(const uniapi_remote* remote) {
    return Guard<char*>(nullptr, [&] { return Dup(Of(remote).link()); });
}
char* uniapi_remote_qr(const uniapi_remote* remote) {
    return Guard<char*>(nullptr, [&] { return Dup(Of(remote).qr()); });
}
char* uniapi_qr_svg(const char* text) {
    return Guard<char*>(nullptr, [&] { return Dup(uniapi::qrSvg(text ? text : "")); });
}

int uniapi_remote_browsers(const uniapi_remote* remote, uniapi_remote_browser* out, int max) {
    return Guard(0, [&] {
        const std::vector<uniapi::RemoteBrowser> browsers = Of(remote).browsers();
        for (int i = 0; out && i < max && i < int(browsers.size()); ++i) {
            const uniapi::RemoteBrowser& browser = browsers[size_t(i)];
            out[i].window = Handle(browser.window);
            Fill(out[i].address, browser.address);
            Fill(out[i].agent, browser.agent);
        }
        return int(browsers.size());
    });
}

void uniapi_remote_on_browser(uniapi_remote* remote, uniapi_remote_browser_handler handler, void* user) {
    GuardVoid([&] {
        Of(remote).onBrowser = handler ? std::function<void(uniapi::Window&)>([handler, user](uniapi::Window& window) {
            handler(user, Handle(&window));
        }) : nullptr;
    });
}
void uniapi_remote_on_change(uniapi_remote* remote, uniapi_callback handler, void* user) {
    GuardVoid([&] {
        Of(remote).onChange = handler ? std::function<void()>([handler, user] { handler(user); }) : nullptr;
    });
}

}  // extern "C"
