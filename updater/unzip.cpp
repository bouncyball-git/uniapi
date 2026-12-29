// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "unzip.hpp"

#include "disk.hpp"
#include "feed.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>

namespace uniapi::updater {

namespace {

[[noreturn]] void Bad(const std::string& why) { throw std::runtime_error("the downloaded archive can't be used: " + why); }

uint32_t Read16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
uint32_t Read32(const uint8_t* p) { return Read16(p) | Read16(p + 2) << 16; }

struct Input {
    std::ifstream file;
    uint64_t size = 0;

    void Read(uint64_t at, uint8_t* to, size_t count) {
        if (at > size || count > size - at) Bad("it is cut off");
        file.seekg(std::streamoff(at));
        if (!file.read(reinterpret_cast<char*>(to), std::streamsize(count))) Bad("it can't be read");
    }
};

struct Entry {
    std::string name;
    uint32_t method = 0, crc = 0, packed = 0, size = 0, offset = 0;
    bool executable = false;
};

std::vector<Entry> Entries(Input& in) {
    uint8_t end[22];
    if (in.size < sizeof end) Bad("it is no zip");
    in.Read(in.size - sizeof end, end, sizeof end);
    if (Read32(end) != 0x06054b50) Bad("it is no zip");
    const uint32_t count = Read16(end + 10), size = Read32(end + 12), start = Read32(end + 16);
    if (count == 0xffff || start == 0xffffffff || Read16(end + 8) != count || Read16(end + 4) != 0) Bad("a kind of zip that isn't used here");
    if (uint64_t(start) + size > in.size - sizeof end) Bad("it is cut off");
    std::vector<uint8_t> list(size);
    if (size) in.Read(start, list.data(), size);

    std::vector<Entry> entries;
    std::set<std::string> seen;  // in lower case: some systems' disks take "A" and "a" for one
    size_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (list.size() - at < 46 || Read32(&list[at]) != 0x02014b50) Bad("its list of files is damaged");
        const uint8_t* p = &list[at];
        const size_t name = Read16(p + 28), more = name + Read16(p + 30) + Read16(p + 32);
        if (list.size() - at - 46 < more) Bad("its list of files is damaged");
        Entry entry;
        entry.name.assign(reinterpret_cast<const char*>(p + 46), name);
        entry.method = Read16(p + 10);
        entry.crc = Read32(p + 16);
        entry.packed = Read32(p + 20);
        entry.size = Read32(p + 24);
        entry.offset = Read32(p + 42);
        const uint32_t mode = Read16(p + 4) >> 8 == 3 ? Read32(p + 38) >> 16 : 0;  // from a Unix system
        entry.executable = (mode & 0111) != 0;
        at += 46 + more;
        const uint32_t kind = mode & 0170000;
        if (!entry.name.empty() && entry.name.back() == '/') {  // a folder: made as files need it
            if (!SafeName(std::string_view(entry.name).substr(0, entry.name.size() - 1))) Bad("a name that leads elsewhere: " + entry.name);
            continue;
        }
        if (!SafeName(entry.name)) Bad("a name that leads elsewhere: " + entry.name);
        if (kind != 0 && kind != 0100000) Bad("it holds a link or a device: " + entry.name);
        if (Read16(p + 8) & 1) Bad("it is encrypted");
        if (entry.method != 0 && entry.method != 8) Bad("an unknown way of packing");
        std::string lower = entry.name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
        if (!seen.insert(lower).second) Bad("two files named " + entry.name);
        entries.push_back(std::move(entry));
    }
    return entries;
}

void Extract(Input& in, const Entry& entry, const std::filesystem::path& to, const std::atomic<bool>& cancel) {
    uint8_t head[30];
    in.Read(entry.offset, head, sizeof head);
    if (Read32(head) != 0x04034b50) Bad("it is damaged");
    uint64_t at = uint64_t(entry.offset) + sizeof head + Read16(head + 26) + Read16(head + 28);
    uint64_t left = entry.packed;

    std::filesystem::create_directories(to.parent_path());
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("can't write " + to.u8string());
    uint64_t written = 0;
    mz_ulong crc = MZ_CRC32_INIT;
    auto put = [&](const uint8_t* data, size_t size) {
        if (size > entry.size - written) Bad("it is damaged");
        crc = mz_crc32(crc, data, size);
        if (!out.write(reinterpret_cast<const char*>(data), std::streamsize(size))) throw std::runtime_error("can't write " + to.u8string() + " (disk full?)");
        written += size;
    };

    std::vector<uint8_t> buffer(64 * 1024);
    auto more = [&]() -> size_t {
        if (cancel) throw std::runtime_error("cancelled");
        const size_t size = size_t(std::min<uint64_t>(left, buffer.size()));
        if (size) in.Read(at, buffer.data(), size);
        at += size;
        left -= size;
        return size;
    };
    if (entry.method == 0) {
        while (const size_t size = more()) put(buffer.data(), size);
    } else {
        std::vector<uint8_t> window(TINFL_LZ_DICT_SIZE);
        auto inflate = std::make_unique<tinfl_decompressor>();
        tinfl_init(inflate.get());
        size_t have = 0, used = 0, position = 0;
        for (;;) {
            if (used == have) {
                have = more();
                used = 0;
            }
            size_t input = have - used, output = window.size() - position;
            const tinfl_status status = tinfl_decompress(inflate.get(), buffer.data() + used, &input, window.data(),
                                                         window.data() + position, &output, left ? TINFL_FLAG_HAS_MORE_INPUT : 0);
            used += input;
            put(window.data() + position, output);
            position = (position + output) & (window.size() - 1);
            if (status == TINFL_STATUS_DONE) break;
            if (status < 0 || (status == TINFL_STATUS_NEEDS_MORE_INPUT && !left && used == have)) Bad("it is damaged");
        }
    }
    out.close();
    if (!out || written != entry.size || crc != entry.crc) Bad("it is damaged");
    std::filesystem::permissions(to, std::filesystem::perms(entry.executable ? 0755 : 0644));
    Flush(to);
}

}  // namespace

std::vector<std::string> Unzip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::atomic<bool>& cancel) {
    Input in{std::ifstream(zip, std::ios::binary), std::filesystem::file_size(zip)};
    if (!in.file) Bad("it can't be read");
    std::vector<std::string> names;
    for (const Entry& entry : Entries(in)) {
        Extract(in, entry, folder / std::filesystem::u8path(entry.name), cancel);
        names.push_back(entry.name);
    }
    if (names.empty()) Bad("it is empty");
    return names;
}

}  // namespace uniapi::updater
