// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "disk.hpp"

#include <fcntl.h>
#include <stdio.h>  // renameat2, renamex_np
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <system_error>

namespace uniapi::updater {

void Flush(const std::filesystem::path& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
#ifdef __APPLE__
    if (fcntl(fd, F_FULLFSYNC) != 0)  // fsync leaves it in the drive's own memory
#endif
        fsync(fd);
    close(fd);
}

bool Writable(const std::filesystem::path& folder) { return access(folder.c_str(), W_OK | X_OK) == 0; }

void Hide(const std::filesystem::path&) {}

std::string FileId(const std::filesystem::path& path) {
    struct stat s {};
    return stat(path.c_str(), &s) == 0 ? std::to_string(s.st_dev) + ":" + std::to_string(s.st_ino) : "";
}

bool SameFile(const std::filesystem::path& a, const std::filesystem::path& b) {
    const std::string id = FileId(a);
    return !id.empty() && id == FileId(b);
}

void KeepCopy(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::remove(to, error);
    if (link(from.c_str(), to.c_str()) == 0) return;
    // Under its name only once it is whole: half a copy must never be taken for the file.
    std::filesystem::path part = to;
    part += ".part";
    std::filesystem::remove(part, error);
    std::filesystem::copy_file(from, part);  // with its permissions
    Flush(part);
    std::filesystem::rename(part, to);
}

void Replace(const std::filesystem::path& from, const std::filesystem::path& to, const std::filesystem::path&) {
    std::filesystem::rename(from, to);
}

void Exchange(const std::filesystem::path& a, const std::filesystem::path& b) {
#ifdef __APPLE__
    const int failed = renamex_np(a.c_str(), b.c_str(), RENAME_SWAP);
#else
    const int failed = renameat2(AT_FDCWD, a.c_str(), AT_FDCWD, b.c_str(), RENAME_EXCHANGE);
#endif
    if (failed) throw std::filesystem::filesystem_error("can't change places", a, b, std::error_code(errno, std::generic_category()));
}

bool FolderLock::Take(const std::filesystem::path& folder) {
    Release();
    const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat held {}, now {};
    // The process that had it may have removed the folder meanwhile (and another made it anew).
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 || fstat(fd, &held) != 0 || stat(folder.c_str(), &now) != 0 || held.st_ino != now.st_ino ||
        held.st_dev != now.st_dev || held.st_uid != geteuid()) {
        close(fd);
        return false;
    }
    handle_ = fd;
    return true;
}

void FolderLock::Release() {
    if (Held()) close(int(handle_));
    handle_ = kNone;
}

}  // namespace uniapi::updater
