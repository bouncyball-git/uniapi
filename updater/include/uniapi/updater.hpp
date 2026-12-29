// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// uniapi::updater: the app brings itself up to date. It looks for a newer version, downloads it,
// checks that it comes from the app's maker, puts it in place of the old one and starts it.
//
//   uniapi::updater::Updater updater(app, {
//       "org.example.mixer",                      // the app's id, as in the release
//       "1.3.0",                                  // this version
//       "https://example.org/mixer/update.json",  // where releases are announced
//       {"<public key>"},                         // uniapi-release key
//   });
//   updater.onAvailable = [&](const uniapi::updater::Release& r) { app.emit("update.available", r.version); };
//   updater.onReady = [&] { app.emit("update.ready", nullptr); };
//   app.expose("update.download", [&] { updater.download(); });
//   app.expose("update.restart", [&] { updater.restart(); });
//   updater.check();
//
// It does nothing by itself: the app says when to look, to download and to restart. Releases are
// made with the uniapi-release tool (updater/release), which signs them with the maker's private
// key; one without that signature, another app's, or one that isn't newer is refused.
//
// A new version whose page didn't connect in two starts is taken back at the third: the old one
// is started again, and that release comes with failedBefore. For this the Updater must be made
// at every start, right after the App and before run(): it may then end the process
// (std::exit(0)) and start the old version.
//
// A part of its own: link uniapi_updater (target_link_libraries(myapp PRIVATE uniapi_updater)).
// Use it on the UI thread, as the App; its handlers run there too. On Windows and macOS installing
// is switched off until its tests have passed there: canInstall() is false, check() still tells of
// a new version.

#include <uniapi/uniapi.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace uniapi::updater {

struct Options {
    std::string app;                // the app's id: the same in every release of it
    std::string version;            // this program's: one to four numbers, "1.3.0"
    std::string url;                // the release file: https (http only for this machine, for tests)
    std::vector<std::string> keys;  // public keys (base64): a release signed with any of them counts
};

// A newer version there is.
struct Release {
    std::string version;
    std::string notes;          // as given to uniapi-release: plain text
    uint64_t size = 0;          // of the download
    bool failedBefore = false;  // it was installed here, didn't come up, and was taken back
};

class Updater {
public:
    // Throws std::invalid_argument for a missing id, a version, address or key that isn't one.
    Updater(App& app, Options options);
    ~Updater();  // ends a download; what is ready to be installed is, when the App ends
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    // Looks for a newer version: onAvailable, onUpToDate or onError follows. While it looks or
    // downloads: nothing more. With a version ready to be installed: onReady again.
    void check();
    // Downloads the version onAvailable told of and checks it: onProgress, then onReady or
    // onError. Throws std::runtime_error without one, or where canInstall() is false.
    void download();
    void cancel();  // ends a check or a download; the version stays available
    // Ends the app as quit() does, without asking onCloseRequested, installs the version that is
    // ready, and starts it with this start's arguments. Throws std::runtime_error if none is.
    void restart();
    void installOnExit();  // installs it when the App ends, without starting it. Throws as restart()

    // This version works: it isn't taken back. Happens by itself once the main window's page has
    // connected; for an app whose page never calls uniapi.connect().
    void cameUp();

    // Whether this copy of the app can be replaced: not where its folder isn't writable, or where
    // a package manager keeps it (/usr, a Flatpak). check() works either way: tell the person, and
    // open a download page (uniapi::openURL).
    bool canInstall() const;
    std::optional<Release> available() const;  // what onAvailable told of last
    bool ready() const;                        // downloaded and checked: restart() installs it

    std::function<void(const Release& release)> onAvailable;
    std::function<void()> onUpToDate;
    std::function<void(uint64_t done, uint64_t total)> onProgress;  // bytes; at most 20 times a second
    std::function<void()> onReady;
    // A check or a download failed, or the last installation did (said at the next start; the old
    // version was put back).
    std::function<void(const std::string& why)> onError;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace uniapi::updater
