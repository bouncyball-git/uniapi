// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// Unpacks a release's zip. Only what the release tool writes: plain files, stored or deflated.
// Refused: names that lead elsewhere (absolute, "..", a drive, a backslash) or that a system
// takes for another file's, links, encryption, zip64.

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace uniapi::updater {

// The files' names, '/' between folders, in the zip's order; each on the disk (fsync) under
// `folder`, executable where the zip says so. Throws std::runtime_error; `cancel` set ends it so.
std::vector<std::string> Unzip(const std::filesystem::path& zip, const std::filesystem::path& folder,
                               const std::atomic<bool>& cancel);

}  // namespace uniapi::updater
