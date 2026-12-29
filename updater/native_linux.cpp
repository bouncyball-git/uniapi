// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater on Linux: downloads with libsoup (WebKitGTK's own, so it is in every uniapi app).

#include "native.hpp"

#include "disk.hpp"

#include <uniapi/uniapi.hpp>

#include <libsoup/soup.h>

namespace uniapi::updater {

namespace {

constexpr gsize kPiece = 64 * 1024;
constexpr int kPriority = G_PRIORITY_DEFAULT_IDLE;  // after the page's messages and drawing

// Lives until libsoup has answered the last request it made: after the Fetch, if that went first.
struct Download {
    FetchEvents events;
    bool wanted = true;  // the Fetch is there
    SoupSession* session = nullptr;
    SoupMessage* message = nullptr;
    GInputStream* stream = nullptr;
    GCancellable* cancel = g_cancellable_new();

    ~Download() {
        if (stream) g_object_unref(stream);
        if (message) g_object_unref(message);
        if (session) g_object_unref(session);
        g_object_unref(cancel);
    }
};

void Finish(Download* d, const std::string& error) {
    // The handler may destroy the Fetch: `wanted` is false then, and this still goes here.
    auto done = std::move(d->events.done);
    if (d->wanted && done) done(error);
    if (d->wanted) d->events = {};
    delete d;
}

void Read(Download* d);

void OnRead(GObject* source, GAsyncResult* result, gpointer data) {
    auto* d = static_cast<Download*>(data);
    GError* error = nullptr;
    GBytes* bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), result, &error);
    if (!bytes) {
        const std::string why = error ? error->message : "the download failed";
        g_clear_error(&error);
        return Finish(d, why);
    }
    gsize size = 0;
    const auto* piece = static_cast<const char*>(g_bytes_get_data(bytes, &size));
    if (size && d->wanted) d->events.data(piece, size);
    g_bytes_unref(bytes);
    if (!size || !d->wanted) return Finish(d, "");
    Read(d);
}

void Read(Download* d) { g_input_stream_read_bytes_async(d->stream, kPiece, kPriority, d->cancel, OnRead, d); }

void OnAnswer(GObject*, GAsyncResult* result, gpointer data) {
    auto* d = static_cast<Download*>(data);
    GError* error = nullptr;
    d->stream = soup_session_send_finish(d->session, result, &error);
    if (!d->stream) {
        const std::string why = error ? error->message : "the download failed";
        g_clear_error(&error);
        return Finish(d, why);
    }
    const guint status = soup_message_get_status(d->message);
    if (SOUP_STATUS_IS_REDIRECTION(status)) {
        const char* location = soup_message_headers_get_one(soup_message_get_response_headers(d->message), "Location");
        GUri* target = location ? g_uri_parse_relative(soup_message_get_uri(d->message), location, GUriFlags(SOUP_HTTP_URI_FLAGS), nullptr) : nullptr;
        if (!target) return Finish(d, "the server sent an answer without an address");
        char* text = g_uri_to_string(target);
        const std::string url = text;
        g_free(text);
        g_uri_unref(target);
        auto redirected = std::move(d->events.redirected);
        if (d->wanted && redirected) redirected(url);
        delete d;
        return;
    }
    if (status != SOUP_STATUS_OK) return Finish(d, "the server answered " + std::to_string(status) + " " + soup_status_get_phrase(status));
    Read(d);
}

class SoupFetch final : public Fetch {
public:
    explicit SoupFetch(Download* download) : download_(download) {}
    ~SoupFetch() override;
    void Over() { download_ = nullptr; }

private:
    Download* download_;
};

SoupFetch::~SoupFetch() {
    if (!download_) return;
    download_->wanted = false;
    g_cancellable_cancel(download_->cancel);  // its last answer still comes, and deletes it
}

}  // namespace

std::unique_ptr<Fetch> StartFetch(const Post&, const std::string& url, FetchEvents events) {
    auto* d = new Download;
    auto fetch = std::make_unique<SoupFetch>(d);
    // Over before the last event: a Fetch destroyed later has nothing to end.
    SoupFetch* self = fetch.get();
    d->events.data = std::move(events.data);
    d->events.done = [self, done = std::move(events.done)](const std::string& error) {
        self->Over();
        done(error);
    };
    d->events.redirected = [self, redirected = std::move(events.redirected)](const std::string& to) {
        self->Over();
        redirected(to);
    };
    d->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, nullptr);  // seconds without a byte
    d->message = soup_message_new(SOUP_METHOD_GET, url.c_str());
    if (!d->message) {  // no address: said from the event loop, as everything is
        d->message = soup_message_new(SOUP_METHOD_GET, "http://localhost/");
        g_cancellable_cancel(d->cancel);
    }
    soup_message_add_flags(d->message, SOUP_MESSAGE_NO_REDIRECT);
    soup_message_headers_append(soup_message_get_request_headers(d->message), "Cache-Control", "no-cache");
    soup_session_send_async(d->session, d->message, kPriority, d->cancel, OnAnswer, d);
    return fetch;
}

bool InstallsHere() { return true; }

std::string RunningProgram() {
    const std::string program = executablePath();  // " (deleted)" added when its file is gone or replaced
    return !program.empty() && SameFile("/proc/self/exe", program) ? program : "";
}

bool ManagedPlace(const std::string& program) {
    for (const char* place : {"/usr/", "/bin/", "/sbin/", "/lib/", "/app/", "/snap/", "/var/lib/", "/nix/", "/gnu/"}) {
        if (program.rfind(place, 0) == 0) return program.rfind("/usr/local/", 0) != 0;
    }
    return false;
}

}  // namespace uniapi::updater
