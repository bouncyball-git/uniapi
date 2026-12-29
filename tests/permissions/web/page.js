// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// Every page of the permissions test: it tries what C++ tells it to, and says what came of it.
// It connects under its title, so C++ knows which page is really there whatever its address says.
const app = uniapi.connect({ page: document.title });
const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
app.expose({
    // A call's {value} or {error}.
    call: (name, ...args) => app.native[name](...args)
        .then((value) => ({ value }), (error) => ({ error: String(error.message ?? error) })),
    callWithBytes: (name, size) => app.native[name](new Uint8Array(size))
        .then((value) => ({ value }), (error) => ({ error: String(error.message ?? error) })),
    emit: (name) => { app.emit(name, 1); return true; },
    // Writes a slot of the sink; false where the page has no such sink.
    async put(name) {
        const slot = await Promise.race([app.sink(name).acquire(), wait(400)]);
        if (!slot) return false;
        slot.bytes[0] = 7;
        app.sink(name).publish(slot, 1);
        return true;
    },
    // The ways to look like another page without being it.
    pretend: (address) => { history.pushState({}, '', address); return location.pathname; },
    rewrite: (address) => {
        setTimeout(() => {
            history.pushState({}, '', address);
            document.open();
            document.write('<!doctype html><html><head><title>rewritten</title></head><body>rewritten</body></html>');
            document.close();
        }, 0);
        return true;
    },
    go: (address) => { setTimeout(() => { location.href = address; }, 0); return true; },
    back: () => { setTimeout(() => history.back(), 0); return true; },
    where: () => document.title + ' ' + location.pathname,
    show: (text) => { document.getElementById('log').textContent = text; },
});
