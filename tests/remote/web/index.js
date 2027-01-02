// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The app's own page: receives the stream browsers receive too, and counts its frames.
(() => {
    const app = uniapi.connect({ page: 'own' });
    let frames = 0, volume = -1;
    app.stream('meter', () => { frames++; });
    app.on('volume', (value) => { volume = value; });
    app.expose({ frames: () => frames, heard: () => volume, remote: () => app.remote });
    app.on('line', (line) => { document.querySelector('#log').append(line + '\n'); });
})();
