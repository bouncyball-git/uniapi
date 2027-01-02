/* Copyright (C) 2027 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0 */

/* The app's pages in browsers on the local network, from C: uniapi/remote.hpp (which describes it)
 * for uniapi/uniapi.h. Link uniapi_remote. Use it on the UI thread, as the app.
 *
 *   const char* allow[] = {"volume.*", "state"};
 *   uniapi_remote_options options;
 *   uniapi_remote_options_init(&options);
 *   options.allow = allow;
 *   options.allow_count = 2;
 *   options.remember = "remote";
 *   uniapi_remote* remote = uniapi_remote_new(app, &options);
 *   if (!uniapi_remote_start(remote)) puts(uniapi_last_error());
 */
#ifndef UNIAPI_REMOTE_H
#define UNIAPI_REMOTE_H

#include <uniapi/uniapi.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uniapi_remote uniapi_remote;

typedef struct uniapi_remote_options {
    int port;                 /* 8330 */
    const char* name;         /* on the page that asks for the code; NULL: the app's title */
    const char* hint;         /* where the code is found; NULL: nothing */
    const char* page;         /* what a browser starts with, "/phone.html"; NULL: index.html */
    const char* const* allow; /* the names a browser may use, "volume.*", "*"; none: nothing */
    int allow_count;
    const char* remember;     /* keeps port and code between runs under this name; NULL: doesn't */
    const char* address;      /* to listen on; NULL: 0.0.0.0, every one of this computer's */
    int any_network;          /* 0: private addresses only */
    int max_browsers;         /* 8 */
} uniapi_remote_options;

void uniapi_remote_options_init(uniapi_remote_options* options); /* fills in the defaults above */

/* NULL, and uniapi_last_error says why, for options that can't be. The options are copied. */
uniapi_remote* uniapi_remote_new(uniapi_app* app, const uniapi_remote_options* options);
void uniapi_remote_free(uniapi_remote* remote); /* before uniapi_app_free or after it */

int uniapi_remote_start(uniapi_remote* remote); /* 0: it can't listen on the port (uniapi_last_error) */
void uniapi_remote_stop(uniapi_remote* remote);
int uniapi_remote_running(const uniapi_remote* remote);
int uniapi_remote_was_on(const uniapi_remote* remote); /* when the last run ended (remember) */
int uniapi_remote_port(const uniapi_remote* remote);
int uniapi_remote_set_port(uniapi_remote* remote, int port); /* 0: it can't; the old port stays */
void uniapi_remote_new_code(uniapi_remote* remote);          /* everybody must log in again */

/* Free these with uniapi_free (the list: uniapi_free_list). Without a network the list is empty,
 * and link and qr are "". */
char* uniapi_remote_code(const uniapi_remote* remote);  /* "ABCD-2345" */
char** uniapi_remote_urls(const uniapi_remote* remote); /* the likeliest first */
char* uniapi_remote_link(const uniapi_remote* remote);  /* the first with the code in it */
char* uniapi_remote_qr(const uniapi_remote* remote);    /* that link as a QR code, SVG */
char* uniapi_qr_svg(const char* text);                  /* any text of up to 213 bytes as one */

typedef struct uniapi_remote_browser {
    uniapi_window* window;
    char address[64];
    char agent[304]; /* what the browser says it is, its User-Agent */
} uniapi_remote_browser;
/* Fills out with up to max of the pages connected; returns how many there are. */
int uniapi_remote_browsers(const uniapi_remote* remote, uniapi_remote_browser* out, int max);

/* A browser's page is about to connect: its window, to set handlers on or add to streams. NULL: none. */
typedef void (*uniapi_remote_browser_handler)(void* user, uniapi_window* window);
void uniapi_remote_on_browser(uniapi_remote* remote, uniapi_remote_browser_handler handler, void* user);
/* It started or stopped, its code or port changed, or a browser came or went. */
void uniapi_remote_on_change(uniapi_remote* remote, uniapi_callback handler, void* user);

#ifdef __cplusplus
}
#endif

#endif /* UNIAPI_REMOTE_H */
