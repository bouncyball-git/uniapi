// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// uniapi::Remote: the app's pages in ordinary browsers on the local network, a phone or a tablet
// for instance, beside the app's own window:
//
//   uniapi::RemoteOptions options;
//   options.allow = {"volume.*", "state"};      // what a browser may use: nothing until named
//   options.remember = "remote";                // keeps its code and port between runs
//   uniapi::Remote remote(app, options);
//   remote.start();                             // http://<this computer>:8330
//   show(remote.code(), remote.qr());           // the code to type there, or a link to scan
//
// It is off until start(). Whoever opens the address is asked for the code once; the browser then
// keeps a cookie. The pages are the ones the app serves, and the same uniapi.js runs them:
// calls, events, binary values, streams and sinks work (fetched and uploaded, without shared
// memory). In such a page app.remote is true.
//
// A page in a browser is a Window of the App (Window::remote() is true), from the moment it
// connects until it is closed or reloaded: App::windows() lists it, App::sender() gives it in a
// handler, emit() and call() reach it, and streams do through Stream::addWindow, in onBrowser for
// instance. What is about a real window does nothing there. Functions and events registered with the App are
// shared by every page; `allow` says which of them a browser may use, and App::allow's rules
// count besides. A function that opens a file dialog opens it on this computer: leave it out, or
// ask app.sender()->remote().
//
// The connection is plain HTTP: whoever can listen in on the network can read it, and the code
// too. Use it in networks you trust. By default only private addresses (a home or office network,
// a VPN's) are answered, and an address may try ten wrong codes a minute.
//
// A part of its own: link uniapi_remote (target_link_libraries(myapp PRIVATE uniapi_remote));
// apps that don't carry none of it. Use a Remote on the UI thread, as the App. It ends with its
// destruction or with the App, whichever comes first. The server is cpp-httplib (MIT), on threads
// of its own; like most network code it has the program ignore SIGPIPE (Linux, macOS).

#include <uniapi/uniapi.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace uniapi {

struct RemoteOptions {
    int port = 8330;  // 1024 to 65535 (below, most systems want an administrator)
    // On the page that asks for the code: what it opens (empty: AppOptions::title), and where the
    // code is found, such as "The code is in the app: Options, Remote."
    std::string name;
    std::string hint;
    // The page a browser starts with, such as "/phone.html". Empty: index.html.
    std::string page;
    // The names a browser's page may use: functions (expose), events (on) and sinks, as in
    // App::allow: "state", "volume.*", "*" for everything. Empty: none.
    std::vector<std::string> allow;
    // Keeps port, code, cookies' secret and whether it was on between runs, under this name in the
    // user's config folder (<config>/<program>/uniapi-remote.json, readable by the user only).
    // Empty: nothing is kept, and each run has a new code.
    std::string remember;
    // The address of this computer to listen on. "127.0.0.1": this computer only, for a server of
    // your own in front that adds HTTPS.
    std::string address = "0.0.0.0";
    bool anyNetwork = false;  // answers public addresses too
    int maxBrowsers = 8;      // pages at a time
};

// A browser's page that is connected.
struct RemoteBrowser {
    Window* window = nullptr;
    std::string address;  // "192.168.1.20"
    std::string agent;    // what the browser says it is (its User-Agent), as it came
};

class Remote {
public:
    // Takes what was remembered: the port and code of the last run.
    explicit Remote(App& app, RemoteOptions options = {});
    ~Remote();
    Remote(const Remote&) = delete;
    Remote& operator=(const Remote&) = delete;

    // Answers browsers from now on. Throws std::runtime_error if it can't listen on the port
    // (another program has it).
    void start();
    void stop();  // disconnects them all
    bool running() const;
    // Whether it was on when the last run ended (RemoteOptions::remember), for a program that
    // starts it again: if (remote.wasOn()) remote.start();
    bool wasOn() const;

    int port() const;
    // Listens on another port, at once if it is running. Every browser must log in again. Throws
    // as start(), and std::invalid_argument for a number that is no port; the old port stays then.
    void setPort(int port);
    std::string code() const;  // "ABCD-2345"
    void newCode();            // every browser must log in again, with the new code
    // Where browsers find it, "http://192.168.1.5:8330", the likeliest first; empty without a network.
    std::vector<std::string> urls() const;
    // The first of them with the code in it: who opens it is in. Empty without a network.
    std::string link() const;
    std::string qr() const;  // link() as a QR code: an SVG picture ("" without a network)

    std::vector<RemoteBrowser> browsers() const;

    // A browser's page is about to connect: its Window, to set its own handlers on, or to add to
    // streams. It is gone when its Window::onClosed fires; a reload brings a new one.
    std::function<void(Window& window)> onBrowser;
    // It started or stopped, the code or port changed, or a browser came or went: for a page or a
    // dialog that shows it. Called a moment later, once for several changes.
    std::function<void()> onChange;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// A text, a link for instance, as a QR code: an SVG picture, dark on white. Throws
// std::length_error above 213 bytes.
std::string qrSvg(const std::string& text);

}  // namespace uniapi
