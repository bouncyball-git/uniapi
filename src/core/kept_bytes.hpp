// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// Binary data for the page whose JSON is all that holds it: C fills the memory uniapi_shared_bytes()
// gave, perhaps on another thread, and has only a pointer to it.

#include <uniapi/uniapi.hpp>

namespace uniapi::detail {

// The JSON for it, as to_json's, but a page that reloads or closes meanwhile doesn't end it: it
// lasts until it is sent, or a minute (app.cpp, Downloads).
json KeptUntilSent(const Bytes& bytes);

}  // namespace uniapi::detail
