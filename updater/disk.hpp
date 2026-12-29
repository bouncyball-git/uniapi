// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What the updater needs of the disk beyond std::filesystem (disk_posix.cpp, disk_windows.cpp).

#include <cstdint>
#include <filesystem>
#include <string>

namespace uniapi::updater {

void Flush(const std::filesystem::path& path);  // a file's or folder's changes reach the disk (as far as it can be asked)
bool Writable(const std::filesystem::path& folder);  // files can be put in it and taken from it
void Hide(const std::filesystem::path& folder);      // from the file manager, where the dot before its name doesn't
// What tells a file from every other on this machine, whatever its name; "" if it isn't there.
// A renamed file keeps it.
std::string FileId(const std::filesystem::path& path);
bool SameFile(const std::filesystem::path& a, const std::filesystem::path& b);  // one file under two names; both exist

// A second name for the file, or a copy where the disk has no second names. Throws.
void KeepCopy(const std::filesystem::path& from, const std::filesystem::path& to);
// Renames a file over another, or to a free name. Throws. Windows doesn't overwrite a program that
// runs: there it is moved into `trash` first (a folder made as needed), and for that moment there
// is no file under its name.
void Replace(const std::filesystem::path& from, const std::filesystem::path& to, const std::filesystem::path& trash);
// Two folders change places in one step. Throws, also where the disk can't. (Not on Windows.)
void Exchange(const std::filesystem::path& a, const std::filesystem::path& b);

// A folder only one process works in: locked while this lives.
class FolderLock {
public:
    FolderLock() = default;
    ~FolderLock() { Release(); }
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    bool Take(const std::filesystem::path& folder);  // false: another process has it, or no such folder
    void Release();
    bool Held() const { return handle_ != kNone; }

private:
    static constexpr intptr_t kNone = -1;  // no file descriptor, no HANDLE
    intptr_t handle_ = kNone;
};

}  // namespace uniapi::updater
