/*!
 * Copyright (C) 2027 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */

// The transport of a page in a browser (uniapi::Remote): a WebSocket in place of the web view's
// message channel. The server puts this script before uniapi.js, whose createTransport() takes it.
//
// The app's messages are JSON objects and start with '{'. The others are this transport's own, a
// letter and what goes with it:
//   from the app: t<token>  the connection is made; the page's requests go to /uniapi/remote/<token>/...
//                 p         the answer to a p
//                 g<path>   go to this page (Window::navigate)
//                 c         the app closed this page (Window::close)
//                 f         too many browsers are connected
//   to the app:   p         is it still there?
//
// When the connection is gone, window gets the cancelable event 'uniapi-lost' (detail.reason:
// 'connection', 'closed' or 'full'). Unless the page prevents it, a cover says so, and a page
// whose app answers again loads itself anew.
(function () {
    'use strict';
    const PING_EVERY = 5000;  // ms, while the page is in sight
    const SILENT = 7000;      // no answer for this long: gone
    const WOKEN = 2500;       // the same just after the page came back in sight
    const LOOK_FIRST = 300;   // for the app's return: a connection that slept is gone, the app mostly isn't
    const LOOK_EVERY = 1500;
    const LOOK_LONGEST = 3000;

    window.__uniapiRemote = () => {
        const messageListeners = [];
        const closeListeners = [];
        const waiting = [];     // messages until the connection is made
        let token = null;
        let over = false;
        let leaving = false;    // the page is being left: not worth a word
        let askedAt = 0;        // when the p went that has no answer yet
        let patience = SILENT;

        const socket = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/uniapi/remote?page=` +
                                     encodeURIComponent(location.pathname + location.search));

        function lose(reason) {
            if (over || leaving) return;
            over = true;
            clearInterval(timer);
            socket.close();
            closeListeners.forEach((listener) => listener(reason));
            if (!window.dispatchEvent(new CustomEvent('uniapi-lost', { cancelable: true, detail: { reason } }))) return;
            cover(reason);
            if (reason === 'connection') lookForApp();
        }

        function cover(reason) {
            const box = document.createElement('div');
            box.setAttribute('role', 'alert');
            box.style.cssText = 'position:fixed;inset:0;z-index:2147483647;display:grid;place-content:center;justify-items:center;' +
                'gap:16px;padding:24px;text-align:center;background:rgba(16,20,24,.86);color:#fff;font:17px/1.45 system-ui,sans-serif';
            const text = document.createElement('div');
            text.textContent = {
                connection: 'No connection to the app. This page comes back by itself once it answers.',
                closed: 'The app closed this page.',
                full: 'Too many devices are connected to the app.',
            }[reason];
            box.append(text);
            if (reason !== 'connection') {
                const again = document.createElement('button');
                again.textContent = 'Connect again';
                again.style.cssText = 'padding:10px 18px;border:0;border-radius:8px;background:#fff;color:#16191d;font:inherit';
                again.onclick = () => location.reload();
                box.append(again);
            }
            (document.body || document.documentElement).append(box);
        }

        // Some time, or until the page comes into sight.
        const pause = (time) => new Promise((resolve) => {
            const done = () => {
                clearTimeout(ending);
                document.removeEventListener('visibilitychange', done);
                resolve();
            };
            const ending = setTimeout(done, time);
            document.addEventListener('visibilitychange', done);
        });

        async function lookForApp() {
            // (Never connected, behind a proxy without WebSockets perhaps: the next page won't be either.)
            for (let time = token === null ? LOOK_EVERY : LOOK_FIRST; ; time = LOOK_EVERY) {
                await pause(time);
                if (document.hidden) continue;
                const stop = new AbortController();
                const ending = setTimeout(() => stop.abort(), LOOK_LONGEST);
                try {
                    if ((await fetch('/uniapi/remote/here', { cache: 'no-store', signal: stop.signal })).ok) break;
                } catch { /* not yet */ }
                clearTimeout(ending);
            }
            location.reload();
        }

        function look() {
            if (over || token === null) return;
            const now = performance.now();
            if (askedAt && now - askedAt > patience) {
                lose('connection');
            } else if (!askedAt && !document.hidden) {
                askedAt = now;
                socket.send('p');
            }
        }
        const timer = setInterval(look, PING_EVERY);
        document.addEventListener('visibilitychange', () => {
            if (document.hidden) return;
            askedAt = 0;
            patience = WOKEN;
            look();  // back in sight, on a phone perhaps after hours: ask at once
            setTimeout(look, WOKEN + 50);
        });
        addEventListener('pagehide', () => { leaving = true; });
        addEventListener('pageshow', (event) => {
            leaving = false;
            if (event.persisted) location.reload();  // kept by the browser, its connection wasn't
        });

        socket.onmessage = ({ data }) => {
            askedAt = 0;
            patience = SILENT;
            if (typeof data !== 'string') return;
            switch (data[0]) {
            case '{':
                messageListeners.forEach((listener) => listener(data));
                break;
            case 't':
                token = data.slice(1);
                waiting.splice(0).forEach((text) => socket.send(text));
                break;
            case 'g':
                location.assign(data.slice(1));
                break;
            case 'c':
                lose('closed');
                break;
            case 'f':
                lose('full');
                break;
            }
        };
        socket.onclose = () => lose('connection');

        return {
            remote: true,
            post: (text) => {
                if (over) return;
                if (token === null) waiting.push(text);
                else socket.send(text);
            },
            onMessage: (listener) => messageListeners.push(listener),
            onRegion: () => {},  // no shared memory: fetched and uploaded
            onClose: (listener) => closeListeners.push(listener),
            url: (path) => `/uniapi/remote/${token}${path}`,
        };
    };
})();
