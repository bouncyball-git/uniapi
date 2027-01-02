// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// A page in a real browser: uniapi.js over the WebSocket. What it finds goes to the test as the
// event "report"; loaded again after the connection was lost (sessionStorage), as "back".
(() => {
    const checks = [];
    const check = (name, ok, detail = '') => {
        checks.push({ name, ok: !!ok, detail: String(detail) });
        document.querySelector('#log').append(`${ok ? 'pass' : 'FAIL'}  ${name} ${ok ? '' : detail}\n`);
    };
    const refused = (promise) => promise.then(() => 'not refused', (err) => String(err.message || err));

    const app = uniapi.connect({ page: 'browser' });
    const frames = [];
    app.stream('meter', (bytes, meta) => { frames.push({ bytes: bytes.slice(), meta }); });
    app.expose({ twice: (x) => 2 * x, size: (bytes) => bytes.byteLength });
    let told;
    const event = new Promise((resolve) => { told = resolve; });
    app.on('hello', told);

    let hanging;
    window.addEventListener('uniapi-lost', (e) => {
        sessionStorage.setItem('lost', JSON.stringify({ reason: e.detail.reason }));
        const lost = (key, value) => sessionStorage.setItem('lost', JSON.stringify({ ...JSON.parse(sessionStorage.getItem('lost')), [key]: value }));
        refused(hanging).then((text) => lost('hanging', text));
        refused(app.native.add(1, 2)).then((text) => lost('later', text));
        setTimeout(() => lost('cover', document.querySelector('[role=alert]')?.textContent || ''), 50);
    });

    (async () => {
        await app.ready;
        const before = sessionStorage.getItem('lost');
        if (before) {
            app.emit('back', JSON.parse(before));
            return;
        }
        check('app.remote', app.remote === true);
        check('no shared memory', app.capabilities.sharedMemory === false);
        check('the code is not in the address', location.search === '', location.search);
        check('a call', await app.native.add(2, 3) === 5);
        check('a call not allowed', /may not call/.test(await refused(app.native.secret())), await refused(app.native.secret()));
        const sent = new Uint8Array(300000).map((_, i) => i * 7);
        const back = await app.native.echo(sent);
        check('binary data both ways', back.length === sent.length && back.every((b, i) => b === sent[i]), back.length);
        const sink = app.sink('pixels');
        const slot = await sink.acquire();
        slot.bytes.fill(9, 0, 1000);
        sink.publish(slot, 1000, { n: 1 });
        check('the event', (await event).text === 'hi');
        for (let i = 0; i < 100 && frames.length < 3; i++) await new Promise((resolve) => setTimeout(resolve, 50));
        check('the stream', frames.length >= 3 && frames.every(({ bytes, meta }) => bytes.length === 64 && bytes[0] === meta % 256), frames.length);
        app.emit('report', checks);
        hanging = app.native.never();
    })().catch((err) => {
        check('the page', false, err);
        app.emit('report', checks);
    });
})();
