// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What announces a release (update.json), and its signature. Shared by the updater and by the
// release tool (release/main.cpp). Standard C++, the JSON library and Monocypher only.
//
// The file is one line, a space and the signature in base64:
//   uniapi-update-1 <88 characters>
// and after its newline the release as JSON, which the signature covers to the last byte:
//   {"app": "org.example.mixer", "version": "1.4.0", "notes": "...",
//    "files": {"linux-x64": {"url": "https://...", "size": 123, "sha512": "<128 hex digits>"}}}
// Signed (Ed25519) is the text "uniapi-update-1\n" and then the JSON: the same key signing
// something else can't make a release of it.

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace uniapi::updater {

using PublicKey = std::array<uint8_t, 32>;
using Seed = std::array<uint8_t, 32>;  // the private key

std::string ToBase64(const uint8_t* data, size_t size);
bool FromBase64(std::string_view text, std::vector<uint8_t>& out);  // strict: padded, no spaces
bool ParsePublicKey(std::string_view text, PublicKey& out);
PublicKey PublicKeyOf(const Seed& seed);

// SHA-512, fed piece by piece.
class Sha512 {
public:
    Sha512();
    ~Sha512();
    void Add(const void* data, size_t size);
    std::string Hex();  // once, at the end

private:
    struct State;
    std::unique_ptr<State> state_;
};

// "1.4" or "1.4.0.2": one to four numbers. False for anything else.
bool ValidVersion(std::string_view text);
// Below 0: a is older; 0: the same ("1.4" is "1.4.0"); above 0: newer. Both valid.
int CompareVersions(std::string_view a, std::string_view b);

// https://, or http:// to this machine itself (for tests). Nothing with a user name in it.
bool AllowedUrl(std::string_view url);

// This program's system and processor, as releases name them ("linux-x64").
std::string Platform();
bool KnownPlatform(std::string_view name);

// Whether a name in the zip is a plain relative path that means the same on every system.
bool SafeName(std::string_view name);

struct Archive {
    std::string url;
    uint64_t size = 0;
    std::string sha512;  // hex, lower case
};

struct Feed {
    std::string app;
    std::string version;
    std::string notes;
    std::map<std::string, Archive> files;  // by platform
};

std::string WriteFeed(const Feed& feed, const Seed& key);
// The release in `text`, signed with one of the keys and meant for `app`. Throws
// std::runtime_error saying what is wrong. Nothing in it is looked at before its signature.
Feed ReadFeed(std::string_view text, const std::vector<PublicKey>& keys, std::string_view app);

}  // namespace uniapi::updater
