// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater's C API (uniapi/updater.h) over uniapi::updater::Updater.

#include <uniapi/updater.h>
#include <uniapi/updater.hpp>

#include "c/c_internal.hpp"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

using uniapi::c_api::Guard;
using uniapi::c_api::GuardVoid;

struct uniapi_updater {
    std::unique_ptr<uniapi::updater::Updater> updater;
    std::optional<uniapi::updater::Release> release;  // uniapi_updater_available's: C reads its texts
};

namespace {
std::string Text(const char* text) { return text ? text : ""; }

// The release as C sees it; its texts are r's.
uniapi_update_release ReleaseOf(const uniapi::updater::Release& r) {
    return {r.version.c_str(), r.notes.c_str(), r.size, r.failedBefore ? 1 : 0};
}
}  // namespace

extern "C" {

uniapi_updater* uniapi_updater_new(uniapi_app* app, const char* id, const char* version, const char* url,
                                   const char* const* public_keys, size_t key_count) {
    return Guard<uniapi_updater*>(nullptr, [&] {
        if (!app) throw std::invalid_argument("uniapi_updater_new: no app");
        uniapi::updater::Options options{Text(id), Text(version), Text(url), {}};
        for (size_t i = 0; public_keys && i < key_count; ++i) options.keys.push_back(Text(public_keys[i]));
        auto handle = std::make_unique<uniapi_updater>();
        handle->updater = std::make_unique<uniapi::updater::Updater>(app->app, std::move(options));
        return handle.release();
    });
}

void uniapi_updater_free(uniapi_updater* updater) { delete updater; }

void uniapi_updater_check(uniapi_updater* updater) {
    GuardVoid([&] { updater->updater->check(); });
}
int uniapi_updater_download(uniapi_updater* updater) {
    return Guard(0, [&] {
        updater->updater->download();
        return 1;
    });
}
void uniapi_updater_cancel(uniapi_updater* updater) {
    GuardVoid([&] { updater->updater->cancel(); });
}
int uniapi_updater_restart(uniapi_updater* updater) {
    return Guard(0, [&] {
        updater->updater->restart();
        return 1;
    });
}
int uniapi_updater_install_on_exit(uniapi_updater* updater) {
    return Guard(0, [&] {
        updater->updater->installOnExit();
        return 1;
    });
}
void uniapi_updater_came_up(uniapi_updater* updater) {
    GuardVoid([&] { updater->updater->cameUp(); });
}
int uniapi_updater_can_install(const uniapi_updater* updater) {
    return Guard(0, [&] { return updater->updater->canInstall() ? 1 : 0; });
}
int uniapi_updater_ready(const uniapi_updater* updater) {
    return Guard(0, [&] { return updater->updater->ready() ? 1 : 0; });
}
int uniapi_updater_available(uniapi_updater* updater, uniapi_update_release* out) {
    if (out) *out = {};
    return Guard(0, [&] {
        updater->release = updater->updater->available();
        if (!updater->release) return 0;
        if (out) *out = ReleaseOf(*updater->release);
        return 1;
    });
}

void uniapi_updater_on_available(uniapi_updater* updater, uniapi_update_available_handler handler, void* user) {
    GuardVoid([&] {
        updater->updater->onAvailable = nullptr;
        if (!handler) return;
        updater->updater->onAvailable = [handler, user](const uniapi::updater::Release& r) {
            const uniapi_update_release release = ReleaseOf(r);
            handler(user, &release);
        };
    });
}
void uniapi_updater_on_up_to_date(uniapi_updater* updater, uniapi_callback handler, void* user) {
    GuardVoid([&] { updater->updater->onUpToDate = handler ? std::function<void()>([handler, user] { handler(user); }) : nullptr; });
}
void uniapi_updater_on_progress(uniapi_updater* updater, uniapi_update_progress_handler handler, void* user) {
    GuardVoid([&] {
        updater->updater->onProgress = nullptr;
        if (handler) updater->updater->onProgress = [handler, user](uint64_t done, uint64_t total) { handler(user, done, total); };
    });
}
void uniapi_updater_on_ready(uniapi_updater* updater, uniapi_callback handler, void* user) {
    GuardVoid([&] { updater->updater->onReady = handler ? std::function<void()>([handler, user] { handler(user); }) : nullptr; });
}
void uniapi_updater_on_error(uniapi_updater* updater, uniapi_update_error_handler handler, void* user) {
    GuardVoid([&] {
        updater->updater->onError = nullptr;
        if (handler) updater->updater->onError = [handler, user](const std::string& why) { handler(user, why.c_str()); };
    });
}

}  // extern "C"
