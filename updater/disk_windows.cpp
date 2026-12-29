// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "disk.hpp"

#include <windows.h>

#include <atomic>
#include <system_error>

namespace uniapi::updater {

namespace fs = std::filesystem;

namespace {

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

[[noreturn]] void Fail(const char* what, const fs::path& a, const fs::path& b, DWORD error) {
    throw fs::filesystem_error(what, a, b, std::error_code(int(error), std::system_category()));
}

bool Exists(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// A name nothing has, in a folder made as needed.
fs::path FreeName(const fs::path& folder) {
    static std::atomic<unsigned> next{0};
    std::error_code error;
    fs::create_directories(folder, error);
    for (;;) {
        const fs::path path = folder / (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(next++));
        if (!Exists(path)) return path;
    }
}

}  // namespace

void Flush(const fs::path& path) {
    // A folder's too, where the disk takes it.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    FlushFileBuffers(file);
    CloseHandle(file);
}

bool Writable(const fs::path& folder) {
    // By trying: the rights are a list to be worked out, and the attribute says nothing of folders.
    const fs::path path = folder / (L".uniapi-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

void Hide(const fs::path& folder) {
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(folder.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN);
}

std::string FileId(const fs::path& path) {
    HANDLE file = CreateFileW(path.c_str(), 0, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return "";
    BY_HANDLE_FILE_INFORMATION info{};
    const bool known = GetFileInformationByHandle(file, &info) != 0;
    CloseHandle(file);
    if (!known) return "";
    return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(uint64_t(info.nFileIndexHigh) << 32 | info.nFileIndexLow);
}

bool SameFile(const fs::path& a, const fs::path& b) {
    const std::string id = FileId(a);
    return !id.empty() && id == FileId(b);
}

void KeepCopy(const fs::path& from, const fs::path& to) {
    std::error_code error;
    fs::remove(to, error);
    if (CreateHardLinkW(to.c_str(), from.c_str(), nullptr)) return;
    // Under its name only once it is whole: half a copy must never be taken for the file.
    fs::path part = to;
    part += L".part";
    if (!CopyFileW(from.c_str(), part.c_str(), FALSE)) Fail("can't copy", from, part, GetLastError());
    Flush(part);
    if (!MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) Fail("can't rename", part, to, GetLastError());
}

void Replace(const fs::path& from, const fs::path& to, const fs::path& trash) {
    // Tried for two seconds: virus scanners open new files for a moment.
    for (int tries = 0;; ++tries) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_USER_MAPPED_FILE) Fail("can't rename", from, to, error);
        if (Exists(to)) {  // a program that runs: it can't be overwritten, but it can be moved
            const fs::path aside = FreeName(trash);
            if (MoveFileExW(to.c_str(), aside.c_str(), 0)) {
                if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return;
                error = GetLastError();
                for (int back = 0; back < 40 && !MoveFileExW(aside.c_str(), to.c_str(), 0); ++back) Sleep(50);
            }
        }
        if (tries >= 40) Fail("can't rename", from, to, error);
        Sleep(50);
    }
}

void Exchange(const fs::path& a, const fs::path& b) { Fail("can't change places", a, b, ERROR_NOT_SUPPORTED); }

bool FolderLock::Take(const fs::path& folder) {
    Release();
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    // A file beside the folder that nobody else can open, gone with this process: one in the
    // folder would keep it from being removed.
    fs::path file = folder;
    file += L".lock";
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    handle_ = reinterpret_cast<intptr_t>(handle);
    return true;
}

void FolderLock::Release() {
    if (Held()) CloseHandle(reinterpret_cast<HANDLE>(handle_));
    handle_ = kNone;
}

}  // namespace uniapi::updater
