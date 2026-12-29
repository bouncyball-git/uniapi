// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The Updater (see uniapi/updater.hpp): from a check to the swap. What a release is: feed.hpp;
// putting it in place: install.hpp.

#include <uniapi/updater.hpp>

#include "core/ending.hpp"
#include "disk.hpp"
#include "feed.hpp"
#include "install.hpp"
#include "native.hpp"
#include "unzip.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace uniapi::updater {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

constexpr size_t kFeedLimit = 1 << 20;  // the release file's size at most
constexpr int kRedirects = 10;
constexpr int kStarts = 2;  // a new version gets so many to come up

// Runs fn; an exception escaping it is printed, as uniapi does for handlers.
template <typename F>
void Guarded(const char* what, F&& fn) {
    try {
        fn();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "uniapi: %s failed: %s\n", what, e.what());
    } catch (...) {
        std::fprintf(stderr, "uniapi: %s failed\n", what);
    }
}

void Remove(const fs::path& folder) {
    std::error_code error;
    fs::remove_all(folder, error);
}

}  // namespace

struct Updater::Impl : std::enable_shared_from_this<Updater::Impl> {
    enum class Phase { Idle, Checking, Downloading, Unpacking, Ready };

    App* app = nullptr;
    Updater* owner = nullptr;  // null: it is gone (or the App has ended)
    Options options;
    std::vector<PublicKey> keys;
    fs::path program;  // this program's file; empty: not to be told
    fs::path folder;   // where the update is prepared (install.hpp)

    Phase phase = Phase::Idle;
    std::optional<Release> release;
    Archive archive;
    std::string failedVersion;  // installed here before, and taken back

    std::unique_ptr<Fetch> fetch;
    uint64_t round = 0;  // of the check or download under way: a late event of another is dropped
    std::string feed;
    std::ofstream zip;
    std::unique_ptr<Sha512> hash;
    uint64_t received = 0;
    std::chrono::steady_clock::time_point told{};
    std::thread unpacking;
    std::atomic<bool> stop{false};

    FolderLock lock;
    State state;
    bool installWanted = false, restartWanted = false;
    int confirming = 0;  // the timer waiting for the new version's page
    int endingStep = 0;

    bool CanInstall() const {
        return InstallsHere() && !program.empty() && RunningProgram() == program.u8string() && !ManagedPlace(program.u8string()) && Replaceable(program);
    }

    template <typename... Args>
    void Tell(const char* what, std::function<void(Args...)> Updater::*handler, std::common_type_t<Args>... args) {
        if (!owner || !(owner->*handler)) return;
        auto fn = owner->*handler;  // a copy: it may replace itself
        Guarded(what, [&] { fn(args...); });
    }
    void Error(const std::string& why) { Tell<const std::string&>("Updater::onError", &Updater::onError, why); }

    // Runs fn from the event loop, if the round it belongs to is still the one.
    void Later(std::function<void(Impl&)> fn) {
        app->post([weak = weak_from_this(), fn = std::move(fn), now = round] {
            const auto self = weak.lock();
            if (self && self->owner && self->round == now) fn(*self);
        });
    }

    void Start();
    void CameUp();
    void Get(const std::string& url, int redirects, std::function<void(const char*, size_t)> data, std::function<void(const std::string&)> done);
    void Check();
    void Checked(const std::string& error);
    void Download();
    void Piece(const char* data, size_t size);
    void Downloaded(const std::string& error);
    void Unpacked(const std::string& error);
    void Fail(const std::string& why);
    void Stop();
    void End();
};

// What the last run left: a version just installed (does it come up?), or half of an installation.
void Updater::Impl::Start() {
    program = fs::u8path(RunningProgram());
    if (program.empty()) return;
    folder = UpdateFolder(program);
    std::error_code error;
    if (!fs::exists(folder, error) || !lock.Take(folder)) return;  // (another copy of the app is at it)
    if (!ReadState(folder, state) || state.state == "ready" || state.state == "done") {  // downloaded, never installed; or it came up
        Remove(folder);
        lock.Release();
        return;
    }
    state.root = RootOf(program, state).u8string();  // the app's folder may have been moved
    Recover(folder, state);
    if (state.state == "installed" && state.to == options.version) {
        if (state.starts >= kStarts) {
            std::fprintf(stderr, "uniapi: version %s didn't come up in %d starts: back to %s\n", state.to.c_str(), state.starts, state.from.c_str());
            Restore(folder, state);
        } else {
            ++state.starts;
            WriteState(folder, state);
            confirming = app->every(50ms, [this] {
                if (app->connected()) CameUp();
            });
            return;
        }
    }
    if (state.state == "restored") {
        failedVersion = state.to;  // (the note stays until the next download)
        if (RunningProgram().empty()) {  // this process is the version that was taken back
            if (StartAfterExit(program.u8string())) std::exit(0);
            throw std::runtime_error("the version before was put back, but couldn't be started");
        }
    } else {
        if (state.state == "failed") {
            Later([why = "version " + state.to + " couldn't be installed: " + state.why](Impl& self) { self.Error(why); });
        }
        Remove(folder);  // told; or another version than the one installed was put here by hand
    }
    lock.Release();
}

// The new version works: the old one goes.
void Updater::Impl::CameUp() {
    if (!confirming) return;
    app->cancel(confirming);
    confirming = 0;
    // First of all the note: what can't be removed now (Windows: a file someone has open) must
    // not make the next start count on.
    std::error_code error;
    if (!fs::remove(folder / "state.json", error)) {
        Guarded("noting that this version came up", [&] {
            state.state = "done";
            WriteState(folder, state);
        });
    }
    Remove(folder);
    lock.Release();
}

// One download, its redirects followed here: each to an address that is allowed.
void Updater::Impl::Get(const std::string& url, int redirects, std::function<void(const char*, size_t)> data,
                        std::function<void(const std::string&)> done) {
    if (!AllowedUrl(url)) {
        Later([done, url](Impl&) { done("not a secure address (https): " + url); });
        return;
    }
    FetchEvents events;
    events.data = data;
    events.done = done;
    events.redirected = [this, redirects, data, done](const std::string& to) {
        if (redirects <= 0) return done("the server sends from one address to the next without an end");
        Get(to, redirects - 1, data, done);
    };
    fetch = StartFetch([this](std::function<void()> fn) { app->post(std::move(fn)); }, url, std::move(events));
}

void Updater::Impl::Check() {
    feed.clear();
    Get(options.url, kRedirects,
        [this](const char* data, size_t size) {
            if (feed.size() + size > kFeedLimit) return Checked("the release file is too big to be one");
            feed.append(data, size);
        },
        [this](const std::string& error) { Checked(error); });
}

void Updater::Impl::Checked(const std::string& error) {
    Stop();
    if (!error.empty()) return Error("looking for a new version failed: " + error);
    release.reset();
    try {
        const Feed found = ReadFeed(feed, keys, options.app);
        if (CompareVersions(found.version, options.version) > 0) {
            const auto file = found.files.find(Platform());
            if (file == found.files.end()) throw std::runtime_error("version " + found.version + " isn't there for " + Platform());
            if (!AllowedUrl(file->second.url)) throw std::runtime_error("the release's address isn't a secure one (https)");
            archive = file->second;
            release = Release{found.version, found.notes, archive.size, found.version == failedVersion};
        }
    } catch (const std::exception& e) {
        return Error(e.what());
    }
    if (release) {
        Tell<const Release&>("Updater::onAvailable", &Updater::onAvailable, *release);
    } else {
        Tell<>("Updater::onUpToDate", &Updater::onUpToDate);
    }
}

void Updater::Impl::Download() {
    std::error_code error;
    // What a former try left (or the note of a version taken back). In use: another copy's.
    if (fs::exists(folder, error)) {
        if (!lock.Take(folder)) return Fail("another copy of the app is being updated");
        Remove(folder);
        lock.Release();
    }
    if (!fs::create_directory(folder, error)) return Fail("can't make a folder in " + folder.parent_path().u8string());
    fs::permissions(folder, fs::perms::owner_all, error);
    Hide(folder);
    if (!lock.Take(folder)) return Fail("another copy of the app is being updated");
    zip.open(folder / "download.zip", std::ios::binary | std::ios::trunc);
    hash = std::make_unique<Sha512>();
    received = 0;
    Get(archive.url, kRedirects, [this](const char* data, size_t size) { Piece(data, size); },
        [this](const std::string& e) { Downloaded(e); });
}

void Updater::Impl::Piece(const char* data, size_t size) {
    received += size;
    if (received > archive.size) return Fail("the download is bigger than the release says");
    hash->Add(data, size);
    if (!zip.write(data, std::streamsize(size))) return Fail("can't write the download (disk full?)");
    const auto now = std::chrono::steady_clock::now();
    if (now - told < 50ms && received != archive.size) return;
    told = now;
    Tell<uint64_t, uint64_t>("Updater::onProgress", &Updater::onProgress, received, archive.size);
}

void Updater::Impl::Downloaded(const std::string& error) {
    fetch.reset();
    if (!error.empty()) return Fail(error);
    zip.close();
    if (!zip) return Fail("can't write the download (disk full?)");
    if (received != archive.size) return Fail("the download is cut off");
    if (hash->Hex() != archive.sha512) return Fail("the download isn't the file the release names");
    // Unpacked beside the UI thread. The thread is joined before the App ends (Stop), so posting is safe.
    phase = Phase::Unpacking;
    stop = false;
    unpacking = std::thread([this, now = round] {
        std::string why;
        State planned;
        try {
            const std::vector<std::string> files = Unzip(folder / "download.zip", folder / "new", stop);
            planned = Plan(folder, program, files, options.version, release->version);
        } catch (const std::exception& e) {
            why = e.what();
        }
        app->post([weak = weak_from_this(), now, why, planned = std::move(planned)] {
            const auto self = weak.lock();
            if (!self || !self->owner || self->round != now) return;
            self->state = planned;
            self->Unpacked(why);
        });
    });
}

void Updater::Impl::Unpacked(const std::string& error) {
    unpacking.join();
    if (!error.empty()) return Fail(error);
    phase = Phase::Ready;
    std::error_code ignored;
    fs::remove(folder / "download.zip", ignored);
    Tell<>("Updater::onReady", &Updater::onReady);
}

void Updater::Impl::Fail(const std::string& why) {
    Stop();
    Error("the update failed: " + why);
}

// Ends what is under way; the release stays available.
void Updater::Impl::Stop() {
    ++round;
    fetch.reset();
    stop = true;
    if (unpacking.joinable()) unpacking.join();
    if (zip.is_open()) zip.close();
    zip.clear();
    hash.reset();
    if (phase == Phase::Downloading || phase == Phase::Unpacking || phase == Phase::Ready) {
        if (lock.Held()) Remove(folder);
        lock.Release();
    }
    phase = Phase::Idle;
}

// The App ends: install what is ready and wanted, and start it.
void Updater::Impl::End() {
    endingStep = 0;
    owner = nullptr;
    if (confirming) {
        // Closed before its page connected: that start counts, and the note stays.
        app->cancel(confirming);
        confirming = 0;
    }
    if (phase != Phase::Ready || !installWanted) return Stop();
    if (!CanInstall()) {
        std::fprintf(stderr, "uniapi: version %s not installed: the program was replaced meanwhile\n", state.to.c_str());
        return Stop();
    }
    if (!Install(folder, state)) {
        std::fprintf(stderr, "uniapi: version %s couldn't be installed: %s\n", state.to.c_str(), state.why.c_str());
    }
    phase = Phase::Idle;
    lock.Release();
    if (restartWanted && !StartAfterExit(program.u8string())) std::fprintf(stderr, "uniapi: the new version couldn't be started\n");
}

Updater::Updater(App& app, Options options) : impl_(std::make_shared<Impl>()) {
    if (options.app.empty()) throw std::invalid_argument("Updater: the app's id is missing");
    if (!ValidVersion(options.version)) throw std::invalid_argument("Updater: a version is one to four numbers (\"1.3.0\"), not \"" + options.version + "\"");
    if (!AllowedUrl(options.url)) throw std::invalid_argument("Updater: the release file's address must start with https://, not \"" + options.url + "\"");
    if (options.keys.empty()) throw std::invalid_argument("Updater: no public key (uniapi-release key makes one)");
    for (const std::string& text : options.keys) {
        PublicKey key;
        if (!ParsePublicKey(text, key)) throw std::invalid_argument("Updater: not a public key: \"" + text + "\"");
        impl_->keys.push_back(key);
    }
    impl_->app = &app;
    impl_->owner = this;
    impl_->options = std::move(options);
    // An update folder that can't be read or written must not keep the app from starting.
    Guarded("looking at the last update", [&] { impl_->Start(); });
    // It keeps the Impl: what is ready is installed when the App ends, also when the Updater went first.
    impl_->endingStep = detail::AddEndingStep(app, [impl = impl_] { impl->End(); });
}

Updater::~Updater() {
    Impl& impl = *impl_;
    if (!impl.owner) return;  // the App ended first
    impl.owner = nullptr;
    if (impl.phase != Impl::Phase::Ready || !impl.installWanted) impl.Stop();
}

void Updater::check() {
    Impl& impl = *impl_;
    if (!impl.owner) return;
    if (impl.phase == Impl::Phase::Ready) return impl.Later([](Impl& self) { self.Tell<>("Updater::onReady", &Updater::onReady); });
    if (impl.phase != Impl::Phase::Idle) return;
    impl.phase = Impl::Phase::Checking;
    // From the event loop: before run() no thread may be started yet (libsoup's; see backend_linux.cpp).
    impl.Later([](Impl& self) { self.Check(); });
}

void Updater::download() {
    Impl& impl = *impl_;
    if (!impl.owner || impl.phase == Impl::Phase::Downloading || impl.phase == Impl::Phase::Unpacking) return;
    if (impl.phase == Impl::Phase::Ready) return check();
    if (!impl.release) throw std::runtime_error("no new version to download (check() finds one)");
    // The files of the version before are kept until this one's page has connected.
    if (impl.confirming) throw std::runtime_error("this version was just installed and hasn't come up yet");
    if (!impl.CanInstall()) throw std::runtime_error("this copy of the app can't be replaced by itself");
    if (impl.phase == Impl::Phase::Checking) impl.Stop();
    impl.phase = Impl::Phase::Downloading;
    impl.Later([](Impl& self) { self.Download(); });
}

void Updater::cancel() {
    if (impl_->owner && impl_->phase != Impl::Phase::Ready) impl_->Stop();
}

void Updater::restart() {
    installOnExit();
    if (!impl_->owner) return;
    impl_->restartWanted = true;
    impl_->app->quit();
}

void Updater::installOnExit() {
    if (!impl_->owner) return;
    if (impl_->phase != Impl::Phase::Ready) throw std::runtime_error("no new version is ready to be installed");
    impl_->installWanted = true;
}

void Updater::cameUp() {
    if (impl_->owner) impl_->CameUp();
}

bool Updater::canInstall() const { return impl_->CanInstall(); }
std::optional<Release> Updater::available() const { return impl_->release; }
bool Updater::ready() const { return impl_->phase == Impl::Phase::Ready; }

}  // namespace uniapi::updater
