/*!
 * Copyright (C) 2026 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */

// uniapi: the page side. Load it with <script src="/uniapi/uniapi.js"></script>;
// the app serves it itself.
//
//   const app = uniapi.connect({ page: 'demo' });
//   const sum = await app.native.add(1, 2);          // runs a C++ function (app.expose)
//   app.expose({ greet(name) { return 'hi ' + name; } });   // C++ can call these
//   app.unexpose('greet');                            // no longer callable
//   app.on('progress', (data) => ...);                // events from C++ (app.emit)
//   app.off('progress', handler);                     // stops a handler (without one: all of them)
//   app.emit('clicked', { id: 3 });                   // events to C++ (app.on)
//   app.stream('frames', (bytes, meta) => ...);       // large data from C++ (App::stream)
//   app.unstream('frames');                           // stops receiving it
//   const sink = app.sink('pixels');                  // large data to C++ (App::sink):
//   const slot = await sink.acquire();                //   a free slot: slot.buffer, slot.bytes
//   sink.publish(slot, size, meta);                   //   fill it, then hand it over
//   await app.native.thumbnail(file, 200);            // binary data to C++ (uniapi::Bytes)
//   const out = await app.sharedBuffer(size);         // a Uint8Array to fill and pass without a copy
//   app.release(bytes);                               // done with binary data (from C++, or out)
//   await app.returned(out);                          // C++ is done with what was passed in out
//
// Binary values (ArrayBuffer, typed arrays, DataView, Blob/File) can go anywhere in a call's
// arguments or an event's data. They are sent outside the JSON, without base64; C++ takes
// them as uniapi::Bytes. Messages still reach C++ in the order you send them. Where the page has
// shared memory (Windows, Linux) a value is copied once, into shared memory C++ reads as it is;
// one filled in app.sharedBuffer() memory, or a Uint8Array from C++, isn't copied at all. C++
// may keep a value past its call (a Bytes it holds on to): until app.returned() says it has let
// go, don't write into memory you passed. Elsewhere values are uploaded.
//
// Binary data from C++ arrives as a Uint8Array: where the page has shared memory a view of it, the
// very memory C++ wrote, else a downloaded copy. It is yours to keep, read and write; the memory
// goes back to C++ when the page drops it (the garbage collector) or at once with app.release(),
// after which it mustn't be touched (on Windows it is gone: its length reads 0).
//
// Register handlers right after connect(), in the same task: the app only starts sending
// once the page is ready, and that can't happen before your code yields.
//
// Stream bytes are a view of shared memory when the platform supports it (Windows, Linux), and a
// fetched copy otherwise. Either way they are valid only until the handler returns or the
// promise it returns settles; copy anything you keep (bytes.slice()).
//
// A sink slot's buffer is shared memory C++ reads in place when the platform supports it, and a
// buffer of the page's own otherwise (publish then uploads its bytes). From publish() until C++
// hands the slot back (acquire() gives it again) it is C++'s: don't touch its buffer.
//
// The protocol is described at the top of src/core/app.cpp.
(function () {
    'use strict';

    const DOM_STREAM = 'uniapi.dom';
    const UPLOAD_KEY = '$uniapi.upload';      // stands in for binary data; see src/core/app.cpp
    const DOWNLOAD_KEY = '$uniapi.download';  // binary data from C++, fetched before use
    const REGION_KEY = '$uniapi.region';      // binary data in shared memory, either way

    // --- Binary data in calls and events ---------------------------------------------------

    function isBinary(value) {
        return value instanceof ArrayBuffer || ArrayBuffer.isView(value) ||
            (typeof Blob !== 'undefined' && value instanceof Blob);
    }

    function isPlainObject(value) {
        if (value === null || typeof value !== 'object') return false;
        const proto = Object.getPrototypeOf(value);
        return proto === Object.prototype || proto === null;
    }

    // Each object is looked at once (`seen`): one that contains itself ends there.
    function containsBinary(value, seen = new Set(), depth = 0) {
        if (value === null || typeof value !== 'object') return false;
        if (isBinary(value)) return true;
        if (depth > 64 || seen.has(value)) return false;
        seen.add(value);
        if (Array.isArray(value)) return value.some((item) => containsBinary(item, seen, depth + 1));
        if (isPlainObject(value)) return Object.values(value).some((item) => containsBinary(item, seen, depth + 1));
        return false;
    }

    // A copy of `value`, as it is now, with each binary value replaced by a placeholder, which
    // `found` collects as {placeholder, body}. Throws for what JSON can't hold: a value inside
    // itself (`above`: what this one is in), a BigInt.
    function replaceBinary(value, found, above = new Set()) {
        if (isBinary(value)) {
            const placeholder = {};
            found.push({ placeholder, body: value });
            return placeholder;
        }
        if (value === null || typeof value !== 'object') return value;
        if (above.has(value)) throw new TypeError('uniapi: a value that contains itself can\'t be sent');
        const isArray = Array.isArray(value);
        if (above.size > 64 || !(isArray || isPlainObject(value))) {  // a Date, an object of a class
            const text = JSON.stringify(value);
            return text === undefined ? undefined : JSON.parse(text);
        }
        above.add(value);
        let copy;
        if (isArray) {
            copy = value.map((item) => replaceBinary(item, found, above));
        } else {
            copy = {};
            for (const [key, item] of Object.entries(value)) copy[key] = replaceBinary(item, found, above);
        }
        above.delete(value);
        return copy;
    }

    // A message's JSON. Half an emoji (a lone surrogate, e.g. after slice()) isn't
    // valid Unicode; C++'s JSON parser refuses it and would drop the whole message, leaving a
    // call unanswered. It is sent as U+FFFD instead, as TextEncoder does.
    const LONE_SURROGATE = /[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?<![\uD800-\uDBFF])[\uDC00-\uDFFF]/g;
    function jsonOf(message) {
        const text = JSON.stringify(message);
        // JSON.stringify writes such a half as an escape, and a whole emoji as it is.
        return /\\ud[89a-f]/.test(text) ? JSON.stringify(message, wellFormed) : text;
    }

    function wellFormed(key, value) {
        if (typeof value === 'string') return value.replace(LONE_SURROGATE, '\uFFFD');
        if (value === null || typeof value !== 'object' || Array.isArray(value)) return value;
        const keys = Object.keys(value);
        if (keys.every((name) => name.search(LONE_SURROGATE) < 0)) return value;
        return Object.fromEntries(keys.map((name) => [name.replace(LONE_SURROGATE, '\uFFFD'), value[name]]));
    }

    // --- Transport: the platform's message channel ------------------------------------

    function createTransport() {
        const webview = window.chrome && window.chrome.webview;
        if (webview) {  // Windows, WebView2
            return {
                post: (text) => webview.postMessage(text),
                onMessage: (listener) => webview.addEventListener('message', (e) => listener(e.data)),
                onRegion: (listener) => webview.addEventListener('sharedbufferreceived', (e) =>
                    listener(e.additionalData, e.getBuffer(), (buffer) => webview.releaseBuffer(buffer))),
            };
        }
        // WebKitGTK (Linux): the app gives the top frame a bridge to its message handler, which
        // is kept out of reach of iframes (see AddBridge in backend_linux.cpp).
        const post = window.__uniapiPost;
        if (typeof post === 'function') {
            const messageListeners = [];
            const regionListeners = [];
            // Native code calls these: messages through evaluate_javascript, shared regions from
            // the web process extension.
            window.__uniapi = {
                receive: (text) => messageListeners.forEach((l) => l(text)),
                region: (info, buffer) => regionListeners.forEach((l) => l(info, buffer, () => {})),
            };
            return {
                post: (text) => post(text),
                onMessage: (listener) => messageListeners.push(listener),
                onRegion: (listener) => regionListeners.push(listener),
            };
        }
        // A browser (uniapi::Remote): the app's server put its transport (remote/web/remote.js)
        // before this script. It also has url (where this page's own requests go) and onClose.
        if (typeof window.__uniapiRemote === 'function') return window.__uniapiRemote();
        throw new Error('uniapi: this page is not running inside a uniapi app');
    }

    // --- DOM command lists (see include/uniapi/dom.hpp) -------------------------------

    function createDomApplier() {
        const nodes = new Map();  // ID 0 is document.body, looked up when used (connect() may run in <head>)
        const decoder = new TextDecoder();
        return (bytes) => {
            const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            let offset = 0;
            const u8 = () => view.getUint8(offset++);
            const u32 = () => {
                const value = view.getUint32(offset, true);
                offset += 4;
                return value;
            };
            const string = () => {
                const length = u32();
                const text = decoder.decode(bytes.subarray(offset, offset + length));
                offset += length;
                return text;
            };
            const node = (id) => {
                const element = id === 0 ? document.body : nodes.get(id);
                if (!element) throw new Error(`uniapi: unknown element id ${id}`);
                return element;
            };
            while (offset < bytes.byteLength) {
                const op = u8();
                switch (op) {
                case 1: {  // Bind
                    const id = u32();
                    const selector = string();
                    const element = document.querySelector(selector);
                    if (!element) throw new Error(`uniapi: nothing matches "${selector}"`);
                    nodes.set(id, element);
                    break;
                }
                case 2: {  // Create
                    const id = u32();
                    nodes.set(id, document.createElement(string()));
                    break;
                }
                case 3: {  // Append
                    const parent = node(u32());
                    parent.append(node(u32()));
                    break;
                }
                case 4: {  // Remove
                    const id = u32();
                    node(id).remove();
                    nodes.delete(id);
                    break;
                }
                case 5:  // Clear
                    node(u32()).replaceChildren();
                    break;
                case 6: {  // SetText
                    const element = node(u32());
                    element.textContent = string();
                    break;
                }
                case 7: {  // SetAttribute
                    const element = node(u32());
                    const name = string();
                    element.setAttribute(name, string());
                    break;
                }
                case 8: {  // SetStyle
                    const element = node(u32());
                    const property = string();
                    element.style.setProperty(property, string());
                    break;
                }
                case 9: {  // ToggleClass
                    const element = node(u32());
                    const name = string();
                    element.classList.toggle(name, u8() !== 0);
                    break;
                }
                default:
                    // The rest of the list can't be decoded once an opcode is unknown.
                    throw new Error(`uniapi: unknown DOM opcode ${op} at byte ${offset - 1}`);
                }
            }
        };
    }

    // --- connect() ----------------------------------------------------------------------

    let connected = false;

    function connect(options = {}) {
        // One connection per page: a second one would restart the app's session under it,
        // failing the first one's calls. An iframe would take over the page's session the same way.
        if (connected) throw new Error('uniapi: connect() was already called on this page');
        if (window.top !== window) throw new Error('uniapi: connect() works in the top-level page, not in an iframe');
        const transport = createTransport();
        const requestUrl = transport.url || ((path) => path);
        connected = true;
        const pageName = options.page || 'page';
        const exposed = new Map();        // functions C++ may call
        const eventHandlers = new Map();  // name -> [handler]
        const streamHandlers = new Map([[DOM_STREAM, createDomApplier()]]);
        const pendingCalls = new Map();   // id -> { resolve, reject }
        let nextCallId = 1;
        let lost = false;                 // the connection to the app ended (a browser's only)
        const lostError = () => new Error('the connection to the app is lost');

        // Streams by name: { id, slots, shared }. A replaced stream gets a new id.
        const streams = new Map();
        // Shared regions by stream id. They may arrive before or after the messages that
        // mention them, so they are kept by id and waited for when missing.
        const regions = new Map();        // id -> [ArrayBuffer per slot]
        const regionWaiters = new Map();  // "id/slot" -> [resolve]
        const retired = new Set();        // ids of replaced streams and sinks
        // Sinks by name: { id, slots, size, shared, free (slot numbers the page may fill), local
        // (a buffer per slot without shared memory) }. Slots the page acquires leave `free`; C++
        // gives them back with a free message. sinkWaiters: acquire() calls waiting for a slot
        // (or for the sink itself, before C++ has made it).
        const sinks = new Map();
        const sinkWaiters = new Map();    // name -> [resolve]
        let releaseRegion = () => {};
        // A region that never arrives must not hang the page: after this long the page fetches
        // instead (all streams when it happens while connecting, else just that stream).
        const regionTimeout = options.regionTimeout ?? 3000;
        // Testing only (tests/selftest): ignore shared regions, 'all' or those arriving 'later'
        // than the connection, to exercise that fallback.
        const dropRegions = options._dropRegions;
        let sharedOk = true;  // false once this page gave up on shared memory
        let welcomed = false;

        // Binary values in shared memory: the transfer pool (see src/core/app.cpp). Every time C++
        // shares one of its regions with the page it is a handout, an ArrayBuffer here until the
        // page lets go (done). Handouts may arrive before or after the message naming them:
        // arrived keeps the early ones, abandoned the ones given up on (dropped when they come).
        const arrived = new Map();          // id -> ArrayBuffer
        const transferWaiters = new Map();  // id -> resolve
        const abandoned = new Set();
        // The page's handouts it doesn't keep itself (values from C++, sharedBuffer()s), known by
        // their buffer: passed to C++ as they are, let go when collected or released.
        const handoutOf = new WeakMap();    // ArrayBuffer -> { id, lease }
        const finalizer = typeof FinalizationRegistry === 'function'
            ? new FinalizationRegistry((id) => letGo(id)) : null;
        // Leases: handouts the page writes its values into, kept for the next ones (id -> { id,
        // buffer, busy (being written), idleSince }). lent: how many values passed to C++ in each
        // handout it hasn't let go of yet; the page doesn't write a lease again before.
        const leases = new Map();
        const leaseAnswers = new Map();     // lease request number -> resolve
        let nextLease = 1;
        const lent = new Map();             // id -> values
        const returnWaiters = new Map();    // id -> [resolve] (app.returned)
        let pendingDone = [];
        let leaseTimer = null;
        let transferPool = 2 ** 30;          // idle leases kept, at most (C++'s sharedTransferPool)
        let transferIdle = 10000;           // ms an idle lease is kept (C++'s sharedTransferIdle)
        let transfersOk = true;             // false once a handout didn't arrive: upload instead
        let isReady = false;
        let resolveReady;
        const ready = new Promise((resolve) => { resolveReady = resolve; });
        const capabilities = { sharedMemory: false };

        const send = (message) => transport.post(jsonOf(message));

        // Calls and events with binary data wait for their uploads; later messages queue behind
        // them so C++ still sees everything in order. Until the connection is ready they all
        // wait (the first entry in the queue is `ready` itself), so C++ gets them after onConnect,
        // when it can answer with calls and events of its own.
        let resolveSession;  // the session from the welcome message names this page's uploads
        const sessionKnown = new Promise((resolve) => { resolveSession = resolve; });
        let nextUpload = 1;
        let queued = 1;
        let queue = ready.then(() => { queued--; });

        async function upload(number, body) {
            // WebKitGTK crashes reading a Blob request body in the app (2.52), so send its bytes.
            if (typeof Blob !== 'undefined' && body instanceof Blob) body = await body.arrayBuffer();
            const id = await sessionKnown;
            const response = await fetch(requestUrl(`/uniapi/upload/${id}/${number}`), {
                method: 'POST',
                body,
                headers: { 'Content-Type': 'application/octet-stream' },
            });
            if (!response.ok) throw new Error(`sending binary data failed (${response.status})`);
        }

        // The size of region C++ makes for `size` bytes (as RegionSize in src/core/app.cpp).
        function regionSize(size) {
            const step = size < 1048576 ? 65536 : 1048576;
            return Math.max(65536, Math.ceil(size / step) * step);
        }

        // The page lets go of a handout. At once (release(), a lease closed): C++ hears it before
        // whatever the page sends next, so its memory is there for that. Else (collected) in one
        // done message with the others let go in the same task. Behind the messages still queued:
        // one of them may pass that memory.
        function letGo(id, now = false) {
            if (now) {
                sendInTurn({ t: 'done', transfer: [id] });
                return;
            }
            pendingDone.push(id);
            if (pendingDone.length > 1) return;
            queueMicrotask(() => {
                const ids = pendingDone;
                pendingDone = [];
                sendInTurn({ t: 'done', transfer: ids });
            });
        }

        // A handout the page won't use: its buffer, if it came already, goes at once, else when it comes.
        function abandon(id) {
            const buffer = arrived.get(id);
            arrived.delete(id);
            if (buffer) releaseRegion(buffer);
            else abandoned.add(id);
        }

        // A handout's buffer, or null if it doesn't arrive within regionTimeout (then abandoned).
        function transferFor(id) {
            const buffer = arrived.get(id);
            if (buffer) {
                arrived.delete(id);
                return Promise.resolve(buffer);
            }
            return new Promise((resolve) => {
                const timer = setTimeout(() => {
                    transferWaiters.delete(id);
                    abandoned.add(id);
                    resolve(null);
                }, regionTimeout);
                transferWaiters.set(id, (value) => {
                    clearTimeout(timer);
                    resolve(value);
                });
            });
        }

        // A handout didn't come: binary values are uploaded and downloaded from now on.
        function giveUpTransfers() {
            if (!transfersOk) return;
            transfersOk = false;
            console.warn(`uniapi: shared memory for binary values didn't arrive within ${regionTimeout} ms; ` +
                         'they are uploaded and downloaded instead');
            send({ t: 'unshared', transfers: true });
        }

        const transfersOn = () => transfersOk && sharedOk && capabilities.sharedMemory;

        function leaseIdle(lease) {
            lease.busy = false;
            lease.idleSince = performance.now();
            scheduleLeaseTrim();
        }

        // The smallest idle lease that fits `size` bytes and isn't more than twice what a new one
        // would be, marked busy; or null.
        function takeIdleLease(size) {
            const wanted = regionSize(size);
            let best = null;
            for (const lease of leases.values()) {
                if (lease.busy || lent.has(lease.id)) continue;
                const capacity = lease.buffer.byteLength;
                if (capacity < size || capacity > 2 * wanted) continue;
                if (!best || capacity < best.buffer.byteLength) best = lease;
            }
            if (best) best.busy = true;
            return best;
        }

        // An idle lease, or a new one from C++ (lease); null if none can be had.
        async function takeLease(size) {
            const idle = takeIdleLease(size);
            if (idle) return idle;
            if (!transfersOn()) return null;
            const n = nextLease++;
            const answer = await new Promise((resolve) => {
                const timer = setTimeout(() => {
                    leaseAnswers.delete(n);
                    resolve(undefined);
                }, regionTimeout);
                leaseAnswers.set(n, (value) => {
                    clearTimeout(timer);
                    resolve(value);
                });
                send({ t: 'lease', n, size });
            });
            if (answer === undefined) {  // no answer at all
                giveUpTransfers();
                return null;
            }
            if (answer === null) return null;  // C++ had no memory for it: this value is uploaded
            const buffer = await transferFor(answer.id);
            if (!buffer) {
                letGo(answer.id);
                giveUpTransfers();
                return null;
            }
            const lease = { id: answer.id, buffer, busy: true, idleSince: 0 };
            leases.set(lease.id, lease);
            return lease;
        }

        // Closes idle leases unused for transferIdle, then the longest unused while together they
        // pass the pool (as C++'s free regions).
        function scheduleLeaseTrim() {
            if (leaseTimer === null) leaseTimer = setTimeout(trimLeases, Math.min(2000, Math.max(10, transferIdle / 5)));
        }

        function dropLease(lease) {
            leases.delete(lease.id);
            releaseRegion(lease.buffer);
            letGo(lease.id, true);
        }

        function trimLeases() {
            leaseTimer = null;
            const now = performance.now();
            const idle = [];
            for (const lease of [...leases.values()]) {
                if (lease.busy || lent.has(lease.id)) continue;
                if (now - lease.idleSince >= transferIdle) dropLease(lease);
                else idle.push(lease);
            }
            let total = idle.reduce((sum, lease) => sum + lease.buffer.byteLength, 0);
            idle.sort((a, b) => a.idleSince - b.idleSince);
            while (idle.length && total > transferPool) {
                const lease = idle.shift();
                total -= lease.buffer.byteLength;
                dropLease(lease);
            }
            if (idle.length) scheduleLeaseTrim();
        }

        function lendRegion(placeholder, id, offset, size, lentIds) {
            placeholder[REGION_KEY] = { id, offset, size };
            lent.set(id, (lent.get(id) || 0) + 1);
            lentIds.push(id);
            return 'regions';
        }

        // C++ let go of values passed in these handouts (done), or they were never sent.
        function returnLent(ids) {
            for (const id of ids) {
                const count = (lent.get(id) || 0) - 1;
                if (count > 0) {
                    lent.set(id, count);
                    continue;
                }
                lent.delete(id);
                const lease = leases.get(id);
                if (lease && !lease.busy) leaseIdle(lease);
                const waiters = returnWaiters.get(id);
                returnWaiters.delete(id);
                if (waiters) waiters.forEach((resolve) => resolve());
            }
        }

        const viewOf = (value) => value instanceof ArrayBuffer ? new Uint8Array(value)
            : ArrayBuffer.isView(value) ? new Uint8Array(value.buffer, value.byteOffset, value.byteLength)
            : null;  // a Blob

        async function readBlob(blob, target) {
            if (typeof blob.stream !== 'function') {
                target.set(new Uint8Array(await blob.arrayBuffer()));
                return;
            }
            const reader = blob.stream().getReader();
            let offset = 0;
            for (;;) {
                const { done, value } = await reader.read();
                if (done) break;
                target.set(value, offset);
                offset += value.byteLength;
            }
        }

        // Without waiting: a handout's buffer as it is (no copy), an empty value, or a copy into an
        // idle lease. Null if it has to wait.
        function placeNow(placeholder, body, lentIds) {
            const view = viewOf(body);
            const size = view ? view.byteLength : body.size;
            if (view) {
                const handout = handoutOf.get(view.buffer);
                if (handout) return lendRegion(placeholder, handout.id, view.byteOffset, size, lentIds);
            }
            if (size === 0) {
                placeholder[REGION_KEY] = { id: 0, offset: 0, size: 0 };
                return 'regions';
            }
            if (!view) return null;  // a Blob is read asynchronously
            const lease = takeIdleLease(size);
            if (!lease) return null;
            new Uint8Array(lease.buffer, 0, size).set(view);  // the one copy
            lease.busy = false;
            return lendRegion(placeholder, lease.id, 0, size, lentIds);
        }

        // A copy into a new lease; null if none can be had.
        async function placeLater(placeholder, body, lentIds) {
            const view = viewOf(body);
            const size = view ? view.byteLength : body.size;
            const lease = await takeLease(size);
            if (!lease) return null;
            try {
                const target = new Uint8Array(lease.buffer, 0, size);
                if (view) target.set(view);
                else await readBlob(body, target);
            } catch (err) {
                leaseIdle(lease);
                throw err;
            }
            lease.busy = false;
            return lendRegion(placeholder, lease.id, 0, size, lentIds);
        }

        // One binary value into shared memory, or uploaded: 'regions' or 'uploads' (the message's
        // flag), or a promise of it when that has to wait (the connection, a new lease, an upload).
        function placeBinary(placeholder, body, lentIds, uploadOnly) {
            if (welcomed && !uploadOnly && transfersOn()) {
                const placed = placeNow(placeholder, body, lentIds);
                if (placed) return placed;
            }
            return (async () => {
                await sessionKnown;
                if (!uploadOnly && transfersOn()) {
                    const placed = placeNow(placeholder, body, lentIds) || await placeLater(placeholder, body, lentIds);
                    if (placed) return placed;
                }
                const number = nextUpload++;
                placeholder[UPLOAD_KEY] = number;
                await upload(number, body);
                return 'uploads';
            })();
        }

        // Sends `text`'s message (JSON, or a function that gives it) after those queued and once
        // `waitFor` has settled. The catch keeps the queue itself from rejecting, so one failed
        // message can't skip or fail those after it.
        function sendQueued(text, waitFor, onError) {
            queued++;
            queue = queue.then(() => waitFor).then(() => transport.post(typeof text === 'string' ? text : text()))
                .catch(onError).finally(() => queued--);
        }

        function sendInTurn(message) {
            if (queued === 0) send(message);
            else sendQueued(jsonOf(message), null, () => {});
        }

        // Sends `message`, as it is now, once the binary values in `field` (its args or data) are
        // in shared memory or uploaded (uploadOnly: always uploaded). onError gets the error if an
        // upload fails or the message can't be sent (e.g. a value JSON can't hold, like a BigInt).
        function sendWithBinary(message, field, onError, uploadOnly = false) {
            let pending = null;
            if (containsBinary(message[field])) {
                const found = [];
                try {
                    message[field] = replaceBinary(message[field], found);
                } catch (err) {
                    onError(err);
                    return;
                }
                const lentIds = [];
                const placed = found.map(({ placeholder, body }) => placeBinary(placeholder, body, lentIds, uploadOnly));
                const flag = (kind) => { message[kind] = true; };
                if (placed.every((kind) => typeof kind === 'string')) {
                    placed.forEach(flag);
                } else {
                    // All of them, also after one failed: the memory of the others is given back then.
                    pending = Promise.allSettled(placed).then((results) => {
                        const bad = results.find((result) => result.status === 'rejected');
                        if (bad) throw bad.reason;
                        results.forEach((result) => flag(result.value));
                    });
                    pending.catch(() => {});  // handled in the queue below, not "unhandled"
                }
                const failed = onError;
                onError = (err) => {
                    returnLent(lentIds);  // never sent: C++ won't let go of them
                    failed(err);
                };
            }
            if (pending) {
                sendQueued(() => jsonOf(message), pending, onError);
                return;
            }
            try {
                const text = jsonOf(message);
                if (queued === 0) transport.post(text);
                else sendQueued(text, null, onError);
            } catch (err) {
                onError(err);
            }
        }

        function addStream(info) {
            const previous = streams.get(info.name);
            if (previous && previous.id !== info.id) {
                retired.add(previous.id);
                for (const buffer of regions.get(previous.id) || []) if (buffer) releaseRegion(buffer);
                regions.delete(previous.id);
            }
            streams.set(info.name, {
                id: info.id, slots: info.slots, shared: info.shared && sharedOk,
            });
        }

        function wakeSink(name) {
            const waiters = sinkWaiters.get(name);
            sinkWaiters.delete(name);
            if (waiters) waiters.forEach((resolve) => resolve());
        }

        function addSink(info) {
            const previous = sinks.get(info.name);
            if (previous && previous.id !== info.id) {
                retired.add(previous.id);
                for (const buffer of regions.get(previous.id) || []) if (buffer) releaseRegion(buffer);
                regions.delete(previous.id);
            }
            sinks.set(info.name, {
                id: info.id, slots: info.slots, size: info.size, shared: info.shared && sharedOk,
                free: new Set(info.free || []), local: [],
            });
            wakeSink(info.name);
        }

        // The regions didn't all arrive while connecting: fetch every stream from now on.
        function giveUpSharedMemory() {
            console.warn(`uniapi: shared memory regions didn't arrive within ${regionTimeout} ms; ` +
                         'streams use the fetch fallback');
            sharedOk = false;
            transfersOk = false;
            capabilities.sharedMemory = false;
            for (const entry of streams.values()) entry.shared = false;
            for (const entry of sinks.values()) entry.shared = false;  // (sinks upload instead)
            for (const list of regions.values()) for (const buffer of list) if (buffer) releaseRegion(buffer);
            regions.clear();
            for (const waiters of regionWaiters.values()) waiters.forEach((resolve) => resolve());
            regionWaiters.clear();
        }

        function missingRegions() {
            let missing = 0;
            for (const entry of [...streams.values(), ...sinks.values()]) {
                if (!entry.shared) continue;
                const list = regions.get(entry.id) || [];
                for (let slot = 0; slot < entry.slots; slot++) if (!list[slot]) missing++;
            }
            return missing;
        }

        function checkReady() {
            if (isReady || !welcomed || missingRegions() > 0) return;
            isReady = true;
            send(sharedOk ? { t: 'ready' } : { t: 'ready', sharedMemory: false });
            resolveReady(app);
        }

        // The region, or null if it doesn't arrive within regionTimeout.
        function regionFor(id, slot) {
            const buffer = (regions.get(id) || [])[slot];
            if (buffer) return buffer;
            return new Promise((resolve) => {
                const key = `${id}/${slot}`;
                const done = () => {
                    clearTimeout(timer);
                    resolve((regions.get(id) || [])[slot] || null);
                };
                const timer = setTimeout(() => {
                    const waiters = regionWaiters.get(key) || [];
                    const index = waiters.indexOf(done);
                    if (index >= 0) waiters.splice(index, 1);
                    if (waiters.length === 0) regionWaiters.delete(key);
                    resolve(null);
                }, regionTimeout);
                if (!regionWaiters.has(key)) regionWaiters.set(key, []);
                regionWaiters.get(key).push(done);
            });
        }

        transport.onRegion((info, buffer, release) => {
            releaseRegion = release;
            const dropped = dropRegions === 'all' || (dropRegions === 'later' && isReady);
            if (info && info.transfer !== undefined) {  // a handout: kept apart from streams' and sinks'
                const id = info.transfer;
                if (dropped || abandoned.delete(id)) {
                    release(buffer);
                    return;
                }
                const waiter = transferWaiters.get(id);
                transferWaiters.delete(id);
                if (waiter) waiter(buffer);
                else arrived.set(id, buffer);
                return;
            }
            // Not wanted: a replaced stream's, after giving up on shared memory, or for a stream
            // that already switched to fetching because its regions came too late.
            const fetching = (id) => [...streams.values(), ...sinks.values()].some((entry) => entry.id === id && !entry.shared);
            if (!info || info.id === undefined || retired.has(info.id) || !sharedOk || dropped || fetching(info.id)) {
                release(buffer);
                return;
            }
            if (!regions.has(info.id)) regions.set(info.id, []);
            const list = regions.get(info.id);
            if (list[info.slot]) release(list[info.slot]);
            list[info.slot] = buffer;
            const key = `${info.id}/${info.slot}`;
            const waiters = regionWaiters.get(key);
            regionWaiters.delete(key);
            if (waiters) waiters.forEach((resolve) => resolve());
            checkReady();
        });

        // Binary data from C++ (uniapi::Bytes) arrives as placeholders, each fetched once and
        // replaced by a Uint8Array before the message is handled. Messages after one that is
        // still downloading wait for it, so they are handled in the order C++ sent them.
        let inbound = Promise.resolve();
        let inboundQueued = 0;

        async function download(token) {
            const response = await fetch(requestUrl(`/uniapi/download/${encodeURIComponent(token)}`));
            if (!response.ok) throw new Error(`receiving binary data failed (${response.status})`);
            return new Uint8Array(await response.arrayBuffer());
        }

        // A value in a handout: a view of its buffer, which is the page's until it lets go. If the
        // handout doesn't arrive it is fetched instead (which ends the handout).
        async function receiveValue({ id, offset, size }) {
            if (!id) return new Uint8Array(0);
            const buffer = await transferFor(id);
            if (buffer) {
                handoutOf.set(buffer, { id, lease: false });
                if (finalizer) finalizer.register(buffer, id, buffer);
                return new Uint8Array(buffer, offset, size);
            }
            giveUpTransfers();
            const response = await fetch(requestUrl(`/uniapi/transfer/${id}`));
            if (!response.ok) throw new Error(`receiving binary data failed (${response.status})`);
            return new Uint8Array(await response.arrayBuffer());
        }

        // `value` with every download or region placeholder replaced (in place) by its bytes.
        async function resolveDownloads(value, depth = 0) {
            if (value === null || typeof value !== 'object' || depth > 64) return value;
            if (!Array.isArray(value)) {
                const keys = Object.keys(value);
                if (keys.length === 1 && keys[0] === DOWNLOAD_KEY && typeof value[DOWNLOAD_KEY] === 'string') {
                    return download(value[DOWNLOAD_KEY]);
                }
                if (keys.length === 1 && keys[0] === REGION_KEY && value[REGION_KEY] && typeof value[REGION_KEY] === 'object') {
                    return receiveValue(value[REGION_KEY]);
                }
            }
            await Promise.all(Object.keys(value).map(async (key) => {
                value[key] = await resolveDownloads(value[key], depth + 1);
            }));
            return value;
        }

        const payloadField = { result: 'value', call: 'args', event: 'data' };

        function receive(message) {
            if (!message.downloads && !message.regions && inboundQueued === 0) {
                handle(message);
                return;
            }
            inboundQueued++;
            let downloads = null;
            const field = payloadField[message.t];
            if ((message.downloads || message.regions) && field) {
                // Start fetching now; handle it when the messages before it are done.
                downloads = resolveDownloads(message[field]).then((value) => { message[field] = value; });
                downloads.catch(() => {});  // handled in the queue below, not "unhandled"
            }
            inbound = inbound
                .then(() => downloads)
                .then(() => handle(message), (err) => {
                    console.error('uniapi: binary data from C++ could not be received', err);
                    const error = String(err && err.message || err);
                    if (message.t === 'call') {
                        send({ t: 'result', id: message.id, ok: false, error });
                    } else if (message.t === 'result') {
                        const pending = pendingCalls.get(message.id);
                        pendingCalls.delete(message.id);
                        if (pending) pending.reject(new Error(error));
                    }
                })
                // Keeps the queue from rejecting, so a failure can't fail the messages after it.
                .catch((err) => console.error('uniapi: handling a message failed', err))
                .finally(() => inboundQueued--);
        }

        transport.onMessage((text) => {
            let message;
            try {
                message = JSON.parse(text);
            } catch {
                return;
            }
            // Not kept in order with the rest: C++ let go of values, or answers a lease.
            if (message.t === 'done') {
                returnLent(Array.isArray(message.transfer) ? message.transfer : []);
                return;
            }
            if (message.t === 'lease') {
                const answer = leaseAnswers.get(message.n);
                leaseAnswers.delete(message.n);
                if (answer) answer(message.failed ? null : { id: message.id, size: message.size });
                else if (!message.failed) {  // it came too late
                    abandon(message.id);
                    letGo(message.id);
                }
                return;
            }
            receive(message);
        });

        function handle(message) {
            switch (message.t) {
            case 'welcome':
                capabilities.sharedMemory = !!message.sharedMemory;
                if (typeof message.transferPool === 'number') transferPool = message.transferPool;
                if (typeof message.transferIdle === 'number') transferIdle = message.transferIdle;
                resolveSession(message.session);
                message.streams.forEach(addStream);
                (message.sinks || []).forEach(addSink);
                welcomed = true;
                checkReady();
                if (!isReady) {
                    setTimeout(() => {
                        if (isReady) return;
                        giveUpSharedMemory();
                        checkReady();
                    }, regionTimeout);
                }
                break;
            case 'stream':  // C++ created or replaced a stream; its regions come separately
                addStream(message.stream);
                break;
            case 'frame':
                deliver(message);
                break;
            case 'sink':  // C++ created or replaced a sink; its regions come separately
                addSink(message.sink);
                break;
            case 'free': {  // C++ is done with a sink's slot (or refused what was put in it)
                const entry = sinks.get(message.sink);
                if (!entry || entry.id !== message.id) break;  // a replaced sink's
                if (message.refused) console.warn(`uniapi: sink "${message.sink}" refused slot ${message.slot}`);
                entry.free.add(message.slot);
                wakeSink(message.sink);
                break;
            }
            case 'call':
                answer(message);
                break;
            case 'result': {
                const pending = pendingCalls.get(message.id);
                if (!pending) return;
                pendingCalls.delete(message.id);
                if (message.ok) pending.resolve(message.value);
                else pending.reject(new Error(message.error));
                break;
            }
            case 'event':
                for (const handler of eventHandlers.get(message.name) || []) {
                    try {
                        handler(message.data);
                    } catch (err) {
                        console.error(`uniapi: handler for event "${message.name}" failed`, err);
                    }
                }
                break;
            }
        }

        // Frames reach a stream's handler in the order C++ published them, even when their bytes
        // are ready out of order (fetches finishing in any order, a region arriving late). That
        // matters for DOM lists, where a later list can use an element an earlier one created.
        // A handler may still hold its slot (a pending promise) while the next frame arrives.
        const handlerTurns = new Map();  // stream name -> resolves once the previous frame's handler was called

        async function deliver({ stream, id, slot, size, meta }) {
            const previousTurn = handlerTurns.get(stream) || Promise.resolve();
            let turnDone;
            handlerTurns.set(stream, new Promise((resolve) => { turnDone = resolve; }));
            const entry = streams.get(stream);
            try {
                // A frame of a stream that has since been replaced is dropped unread.
                if (entry && entry.id === id && streamHandlers.has(stream)) {
                    let bytes = null;
                    if (entry.shared) {
                        const buffer = (regions.get(id) || [])[slot] || await regionFor(id, slot);
                        if (streams.get(stream) !== entry) return;  // replaced while waiting
                        if (buffer) {
                            bytes = new Uint8Array(buffer, 0, size);
                        } else if (entry.shared) {
                            // Its regions never came: fetch this stream from now on.
                            console.warn(`uniapi: shared memory for stream "${stream}" didn't arrive; ` +
                                         'it uses the fetch fallback');
                            entry.shared = false;
                            send({ t: 'unshared', stream, id });
                        }
                    }
                    if (!bytes) {
                        const response = await fetch(requestUrl(`/uniapi/stream/${encodeURIComponent(stream)}/${slot}`));
                        if (!response.ok) throw new Error(`fetching stream data failed (${response.status})`);
                        bytes = new Uint8Array(await response.arrayBuffer());
                    }
                    await previousTurn;
                    if (streams.get(stream) !== entry) return;  // replaced while waiting its turn
                    const handler = streamHandlers.get(stream);  // the one there now
                    if (!handler) return;                       // unstream() while waiting
                    const handled = handler(bytes, meta);
                    turnDone();
                    await handled;
                }
            } catch (err) {
                console.error(`uniapi: stream "${stream}" handler failed`, err);
            } finally {
                previousTurn.then(turnDone);  // a skipped frame still keeps its place in line
                send({ t: 'release', stream, id, slot });
            }
        }

        // A sink's handle (app.sink): acquire() waits for a free slot and gives { buffer, bytes }
        // to fill (shared memory where C++ reads it in place, else a buffer of the page's own);
        // publish() hands it to C++ with its size and meta (uploading its bytes without shared
        // memory). Until C++ gives it back the slot is C++'s: the page mustn't touch its buffer.
        function sinkHandle(name) {
            return {
                name,
                get shared() { const entry = sinks.get(name); return !!(entry && entry.shared); },
                get size() { const entry = sinks.get(name); return entry ? entry.size : 0; },
                async acquire() {
                    await ready;
                    for (;;) {
                        const entry = sinks.get(name);
                        if (!entry) send({ t: 'missing', sink: name });  // C++ says why, if it may not have it
                        if (entry && entry.free.size) {
                            const index = entry.free.values().next().value;
                            entry.free.delete(index);
                            let buffer = null;
                            if (entry.shared) {
                                buffer = (regions.get(entry.id) || [])[index] || await regionFor(entry.id, index);
                                if (sinks.get(name) !== entry) continue;  // replaced while waiting
                                if (!buffer && entry.shared) {
                                    // Its regions never came: upload from now on.
                                    console.warn(`uniapi: shared memory for sink "${name}" didn't arrive; ` +
                                                 'it uploads instead');
                                    entry.shared = false;
                                    send({ t: 'unshared', sink: name, id: entry.id });
                                }
                            }
                            if (!buffer || !entry.shared) {
                                buffer = entry.local[index] || (entry.local[index] = new ArrayBuffer(entry.size));
                            }
                            return { sink: name, id: entry.id, index, buffer, bytes: new Uint8Array(buffer) };
                        }
                        await new Promise((resolve) => {
                            if (!sinkWaiters.has(name)) sinkWaiters.set(name, []);
                            sinkWaiters.get(name).push(resolve);
                        });
                    }
                },
                // False if the sink has been replaced since the slot was acquired (it is dropped).
                publish(slot, size, meta = null) {
                    const entry = sinks.get(slot.sink);
                    if (!entry || entry.id !== slot.id) return false;
                    if (!Number.isInteger(size) || size < 0 || size > entry.size) {
                        throw new RangeError(`uniapi: sink "${slot.sink}" slots hold 0 to ${entry.size} bytes`);
                    }
                    const message = { t: 'put', sink: slot.sink, id: slot.id, slot: slot.index, size, meta };
                    const inRegion = entry.shared && (regions.get(entry.id) || [])[slot.index] === slot.buffer;
                    if (!inRegion) message.data = new Uint8Array(slot.buffer, 0, size);
                    // Through the queue: after any message still waiting for its uploads. (A
                    // sink's bytes go in its own regions, or uploaded: not through the pool.)
                    sendWithBinary(message, 'data', (err) => {
                        console.error(`uniapi: sink "${slot.sink}" slot not sent`, err);
                        const now = sinks.get(slot.sink);
                        if (now && now.id === slot.id) {  // the slot is the page's again
                            now.free.add(slot.index);
                            wakeSink(slot.sink);
                        }
                    }, true);
                    return true;
                },
            };
        }

        async function answer({ id, fn, args }) {
            const target = exposed.get(fn);
            try {
                if (!target) throw new Error(`there is no JavaScript function named "${fn}"`);
                const value = await target(...(args || []));
                // Binary data in the result goes to C++ like call arguments do.
                sendWithBinary({ t: 'result', id, ok: true, value: value === undefined ? null : value }, 'value',
                               (err) => send({ t: 'result', id, ok: false, error: String(err && err.message || err) }));
            } catch (err) {
                send({ t: 'result', id, ok: false, error: String(err && err.message || err) });
            }
        }

        if (transport.onClose) {
            transport.onClose(() => {
                lost = true;
                const pending = [...pendingCalls.values()];
                pendingCalls.clear();
                pending.forEach(({ reject }) => reject(lostError()));
            });
        }

        function call(fn, ...args) {
            if (lost) return Promise.reject(lostError());
            const id = nextCallId++;
            return new Promise((resolve, reject) => {
                pendingCalls.set(id, { resolve, reject });
                sendWithBinary({ t: 'call', id, fn, args }, 'args', (err) => {
                    pendingCalls.delete(id);
                    reject(err);
                });
            });
        }

        const app = {
            // app.native.someFunction(...args) calls the C++ function exposed under that name.
            native: new Proxy({}, {
                get: (_, name) => (name === 'then' || typeof name !== 'string')
                    ? undefined  // so `await app.native` doesn't try to call a "then" function
                    : (...args) => call(name, ...args),
            }),
            call,
            expose(functions) {
                for (const [name, fn] of Object.entries(functions)) exposed.set(name, fn);
                return app;
            },
            // Takes back functions registered with expose(): a call to one then fails as a call
            // to a name never registered does. One that is running finishes its call.
            unexpose(...names) {
                for (const name of names) exposed.delete(name);
                return app;
            },
            on(event, handler) {
                if (!eventHandlers.has(event)) eventHandlers.set(event, []);
                eventHandlers.get(event).push(handler);
                return app;
            },
            // Stops a handler added with on(); without a handler, every handler of the event.
            // The list is replaced, not changed, so a handler may call this while the event
            // is being delivered: the handlers of that delivery still all run.
            off(event, handler) {
                const handlers = eventHandlers.get(event);
                if (!handlers) return app;
                const kept = handler === undefined ? [] : handlers.filter((h) => h !== handler);
                if (kept.length) eventHandlers.set(event, kept);
                else eventHandlers.delete(event);
                return app;
            },
            emit(event, data) {
                sendWithBinary({ t: 'event', name: event, data: data === undefined ? null : data }, 'data',
                               (err) => console.error(`uniapi: event "${event}" not sent`, err));
            },
            stream(name, handler) {
                streamHandlers.set(name, handler);
                return app;
            },
            // The sink C++ made under this name (App::sink): see sinkHandle above.
            sink(name) {
                return sinkHandle(name);
            },
            // Testing only (tests/selftest): the page's side of the transfer pool, its leases (kept
            // by the library), handouts that came before the message naming them, and handouts
            // with values C++ hasn't let go of.
            _transfers() {
                return { leases: leases.size, arrived: arrived.size, lent: lent.size };
            },
            // A Uint8Array of `size` bytes to fill and pass to C++ (in a call, a result, an event)
            // without a copy: shared memory C++ reads as it is, where the page has it (else
            // memory of the page's own, uploaded when passed). Passed, it is lent: write it again
            // once C++ let go (await app.returned(bytes); after a call's answer it usually has).
            // Done with it: app.release(bytes), and the next sharedBuffer() of about its size is
            // that same memory; dropped, it goes back to C++ when it is collected.
            async sharedBuffer(size) {
                if (!Number.isInteger(size) || size < 0) {
                    throw new RangeError('uniapi: sharedBuffer(size) takes a whole number of bytes');
                }
                await ready;
                const lease = size > 0 && transfersOn() ? takeIdleLease(size) || await takeLease(size) : null;
                if (!lease) return new Uint8Array(size);
                leases.delete(lease.id);  // the page's own now: known by its buffer, not kept
                handoutOf.set(lease.buffer, { id: lease.id, lease: true });
                if (finalizer) finalizer.register(lease.buffer, lease.id, lease.buffer);
                return new Uint8Array(lease.buffer, 0, size);
            },
            // Done with binary data in shared memory: a Uint8Array from C++ (its memory goes back
            // at once; it mustn't be touched again) or from sharedBuffer() (kept for the next
            // one). False for anything else (nothing to do).
            release(bytes) {
                const buffer = bytes instanceof ArrayBuffer ? bytes : ArrayBuffer.isView(bytes) ? bytes.buffer : null;
                const handout = buffer && handoutOf.get(buffer);
                if (!handout) return false;
                handoutOf.delete(buffer);
                if (finalizer) finalizer.unregister(buffer);
                if (handout.lease && transfersOn()) {
                    const lease = { id: handout.id, buffer, busy: false, idleSince: 0 };
                    leases.set(lease.id, lease);
                    if (!lent.has(lease.id)) leaseIdle(lease);
                } else {
                    releaseRegion(buffer);
                    letGo(handout.id, true);
                }
                return true;
            },
            // Resolves once C++ let go of what was passed in this memory (a sharedBuffer(), or a
            // Uint8Array from C++ passed back), so the page may write it again; at once if it has.
            returned(bytes) {
                const buffer = bytes instanceof ArrayBuffer ? bytes : ArrayBuffer.isView(bytes) ? bytes.buffer : null;
                const handout = buffer && handoutOf.get(buffer);
                if (!handout || !lent.has(handout.id)) return Promise.resolve();
                return new Promise((resolve) => {
                    if (!returnWaiters.has(handout.id)) returnWaiters.set(handout.id, []);
                    returnWaiters.get(handout.id).push(resolve);
                });
            },
            // Stops receiving a stream: its handler isn't called again (one that is running
            // finishes), and the frames that still arrive are handed back unread.
            unstream(name) {
                streamHandlers.delete(name);
                return app;
            },
            // Shows the window, kept hidden until the page is drawn (AppOptions::showWhenReady):
            // call it once the page has built itself.
            show() {
                send({ t: 'show' });
            },
            // Whether this page is in a browser (uniapi::Remote) rather than a window of the app:
            // there the app's file dialogs and window functions act on its own computer, if at all.
            remote: !!transport.remote,
            ready,
            capabilities,
        };

        send({ t: 'hello', page: pageName });
        return app;
    }

    window.uniapi = { connect };
})();
