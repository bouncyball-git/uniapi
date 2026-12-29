// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "disk.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace uniapi::updater {

void Flush(const std::filesystem::path& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    fsync(fd);
    close(fd);
}

bool Writable(const std::filesystem::path& folder) { return access(folder.c_str(), W_OK | X_OK) == 0; }

bool SameFile(const std::filesystem::path& a, const std::filesystem::path& b) {
    struct stat x {}, y {};
    return stat(a.c_str(), &x) == 0 && stat(b.c_str(), &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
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
    fd_ = fd;
    return true;
}

void FolderLock::Release() {
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
}

}  // namespace uniapi::updater
