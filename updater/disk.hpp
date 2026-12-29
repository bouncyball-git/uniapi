// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What the updater needs of the disk beyond std::filesystem. (disk_posix.cpp)

#include <filesystem>
#include <string>

namespace uniapi::updater {

void Flush(const std::filesystem::path& path);  // a file's or folder's changes reach the disk (as far as it can be asked)
bool Writable(const std::filesystem::path& folder);  // files can be put in it and taken from it
bool SameFile(const std::filesystem::path& a, const std::filesystem::path& b);  // one file under two names; both exist

// A second name for the file, or a copy where the disk has no second names. Throws.
void KeepCopy(const std::filesystem::path& from, const std::filesystem::path& to);

// A folder only one process works in: locked while this lives.
class FolderLock {
public:
    FolderLock() = default;
    ~FolderLock() { Release(); }
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    bool Take(const std::filesystem::path& folder);  // false: another process has it, or no such folder
    void Release();
    bool Held() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};

}  // namespace uniapi::updater
