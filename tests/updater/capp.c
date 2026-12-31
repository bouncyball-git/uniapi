/*
 * Copyright (C) 2026 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */
/* The updater test's app over the C API: looks for a version, downloads it and restarts. */
#include <uniapi/updater.h>

#include <stdio.h>
#include <string.h>

typedef struct {
    uniapi_app* app;
    uniapi_updater* updater;
    void (*log)(const char* line);
    int progress;
} capp;

static void on_available(void* user, const uniapi_update_release* release) {
    capp* c = (capp*)user;
    char line[200];
    snprintf(line, sizeof line, "available %s notes=%s size=%d failed=%d", release->version, release->notes, release->size > 1000, release->failed_before);
    c->log(line);
    if (!uniapi_updater_download(c->updater)) c->log(uniapi_last_error());
}
static void on_progress(void* user, uint64_t done, uint64_t total) {
    capp* c = (capp*)user;
    if (done == total) c->progress = 1;
}
static void on_ready(void* user) {
    capp* c = (capp*)user;
    uniapi_update_release release;
    if (!uniapi_updater_available(c->updater, &release) || strcmp(release.version, "1.1.0") != 0 ||
        strcmp(release.notes, "Faster") != 0 || release.size <= 1000 || release.failed_before) {
        c->log("uniapi_updater_available: not what on_available told of");
    }
    c->log(c->progress && uniapi_updater_ready(c->updater) ? "ready" : "ready without progress");
    if (!uniapi_updater_restart(c->updater)) c->log(uniapi_last_error());
}
static void on_up_to_date(void* user) {
    capp* c = (capp*)user;
    c->log("up to date");
    c->log("end");
    uniapi_quit(c->app);
}
static void on_error(void* user, const char* why) {
    capp* c = (capp*)user;
    c->log(why);
    c->log("end");
    uniapi_quit(c->app);
}

void run_capp(uniapi_app* app, const char* version, const char* url, const char* key, void (*log)(const char*)) {
    capp c;
    const char* keys[1];
    memset(&c, 0, sizeof c);
    c.app = app;
    c.log = log;
    keys[0] = key;
    if (uniapi_updater_new(app, "org.example.mixer", "one", url, keys, 1)) log("a wrong version was taken");
    if (!strstr(uniapi_last_error(), "a version is")) log("no reason given for a wrong version");
    c.updater = uniapi_updater_new(app, "org.example.mixer", version, url, keys, 1);
    if (!c.updater) {
        log(uniapi_last_error());
        return;
    }
    if (uniapi_updater_restart(c.updater) || uniapi_updater_install_on_exit(c.updater)) log("restarted without a version");
    if (!uniapi_updater_can_install(c.updater)) log("can't install");
    if (uniapi_updater_available(c.updater, NULL)) log("a release before any check");
    uniapi_updater_on_available(c.updater, on_available, &c);
    uniapi_updater_on_progress(c.updater, on_progress, &c);
    uniapi_updater_on_ready(c.updater, on_ready, &c);
    uniapi_updater_on_up_to_date(c.updater, on_up_to_date, &c);
    uniapi_updater_on_error(c.updater, on_error, &c);
    uniapi_updater_check(c.updater);
    uniapi_run(app);
    uniapi_updater_free(c.updater);
}
