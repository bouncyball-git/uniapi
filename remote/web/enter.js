/*!
 * Copyright (C) 2027 bouncyball
 * Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
 * SPDX-License-Identifier: Apache-2.0
 */

// The page that asks for the code: the dash in the code's middle comes by itself. The value is
// written only where it has to change, as a phone's keyboard may be in the middle of a word.
(function () {
    'use strict';
    const HALF = 4;
    const box = document.querySelector('input');
    const signsOf = (text) => text.replace(/[^a-z0-9]/gi, '');
    box.addEventListener('input', (event) => {
        const signs = signsOf(box.value).slice(0, 2 * HALF);
        const before = Math.min(signsOf(box.value.slice(0, box.selectionStart)).length, signs.length);
        // Deleting back over the dash takes it away: it returns with the next sign.
        const deleted = /^delete/.test(event.inputType || '');
        const dash = signs.length > HALF || (signs.length === HALF && !deleted);
        const text = dash ? `${signs.slice(0, HALF)}-${signs.slice(HALF)}` : signs;
        if (text === box.value) return;
        box.value = text;
        const at = before + (dash && (before > HALF || (before === HALF && !deleted)) ? 1 : 0);
        box.setSelectionRange(at, at);
    });
})();
