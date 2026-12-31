/*
 * Copyright (C) 2026 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */

/* uniapi updater for C: the app brings itself up to date (see uniapi/updater.hpp). Link
 * uniapi_updater. Use it on the UI thread, as the app.
 *
 *   static void on_available(void* user, const uniapi_update_release* release) { ... }
 *
 *   const char* keys[] = {"<public key>"};
 *   uniapi_updater* updater = uniapi_updater_new(app, "org.example.mixer", "1.3.0",
 *       "https://example.org/mixer/update.json", keys, 1);
 *   uniapi_updater_on_available(updater, on_available, app);
 *   uniapi_updater_check(updater);
 */
#ifndef UNIAPI_UPDATER_H
#define UNIAPI_UPDATER_H

#include <uniapi/uniapi.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uniapi_updater uniapi_updater;

/* A newer version there is; valid while the handler runs (from uniapi_updater_available: see there). */
typedef struct uniapi_update_release {
    const char* version;
    const char* notes;
    uint64_t size;     /* of the download, bytes */
    int failed_before; /* it was installed here, didn't come up, and was taken back */
} uniapi_update_release;

/* Made at every start, right after the app and before uniapi_run: a new version that didn't come
 * up in two starts is taken back here, which ends the process and starts the old one. NULL, and
 * uniapi_last_error says why, for a version, address or key that isn't one. */
uniapi_updater* uniapi_updater_new(uniapi_app* app, const char* id, const char* version, const char* url,
                                   const char* const* public_keys, size_t key_count);
/* Ends a download. What uniapi_updater_restart or _install_on_exit asked for is still installed. */
void uniapi_updater_free(uniapi_updater* updater);

/* Looks for a newer version: on_available, on_up_to_date or on_error follows. */
void uniapi_updater_check(uniapi_updater* updater);
/* Downloads and checks it: on_progress, then on_ready or on_error. 0 if there is none, or this
 * copy can't be replaced (uniapi_last_error). */
int uniapi_updater_download(uniapi_updater* updater);
void uniapi_updater_cancel(uniapi_updater* updater);
/* Ends the app, without asking, installs the version that is ready and starts it. 0 if none is. */
int uniapi_updater_restart(uniapi_updater* updater);
int uniapi_updater_install_on_exit(uniapi_updater* updater); /* ...when the app ends, not started */
/* This version works, and isn't taken back: for an app whose page never calls uniapi.connect()
 * (otherwise that says it). */
void uniapi_updater_came_up(uniapi_updater* updater);
/* Whether this copy can be replaced: not in a folder that isn't writable, or a package's. */
int uniapi_updater_can_install(const uniapi_updater* updater);
int uniapi_updater_ready(const uniapi_updater* updater);
/* What on_available told of last: fills out (may be NULL) and returns 1; 0, and *out zeroed, when
 * there is none. Its texts are valid until the next uniapi_updater_available or _free. */
int uniapi_updater_available(uniapi_updater* updater, uniapi_update_release* out);

typedef void (*uniapi_update_available_handler)(void* user, const uniapi_update_release* release);
typedef void (*uniapi_update_progress_handler)(void* user, uint64_t done, uint64_t total);
typedef void (*uniapi_update_error_handler)(void* user, const char* why);
void uniapi_updater_on_available(uniapi_updater* updater, uniapi_update_available_handler handler, void* user);
void uniapi_updater_on_up_to_date(uniapi_updater* updater, uniapi_callback handler, void* user);
void uniapi_updater_on_progress(uniapi_updater* updater, uniapi_update_progress_handler handler, void* user);
void uniapi_updater_on_ready(uniapi_updater* updater, uniapi_callback handler, void* user);
void uniapi_updater_on_error(uniapi_updater* updater, uniapi_update_error_handler handler, void* user);

#ifdef __cplusplus
}
#endif

#endif /* UNIAPI_UPDATER_H */
