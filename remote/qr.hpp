// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>
#include <vector>

namespace uniapi::detail {

// A text as a QR code (ISO/IEC 18004; bytes, error correction level M): rows of modules, true the
// dark ones, without the quiet zone. Throws std::length_error above 213 bytes (version 10).
std::vector<std::vector<bool>> QrModules(const std::string& text);

}  // namespace uniapi::detail
