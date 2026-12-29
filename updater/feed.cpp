// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "feed.hpp"

#include "monocypher/monocypher-ed25519.h"
#include "monocypher/monocypher.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace uniapi::updater {

namespace {

constexpr std::string_view kHeader = "uniapi-update-1";
constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Signed(std::string_view json) { return std::string(kHeader) + "\n" + std::string(json); }

std::array<uint64_t, 4> Numbers(std::string_view text) {
    std::array<uint64_t, 4> numbers{};
    size_t index = 0;
    for (char c : text) {
        if (c == '.') {
            ++index;
        } else {
            numbers[index] = numbers[index] * 10 + uint64_t(c - '0');
        }
    }
    return numbers;
}

}  // namespace

std::string ToBase64(const uint8_t* data, size_t size) {
    std::string out;
    for (size_t i = 0; i < size; i += 3) {
        const size_t left = size - i;
        const uint32_t bits = uint32_t(data[i]) << 16 | (left > 1 ? uint32_t(data[i + 1]) << 8 : 0) | (left > 2 ? data[i + 2] : 0);
        out += kDigits[bits >> 18];
        out += kDigits[bits >> 12 & 63];
        out += left > 1 ? kDigits[bits >> 6 & 63] : '=';
        out += left > 2 ? kDigits[bits & 63] : '=';
    }
    return out;
}

bool FromBase64(std::string_view text, std::vector<uint8_t>& out) {
    out.clear();
    if (text.size() % 4 != 0) return false;
    for (size_t i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        const int padding = last ? (text[i + 3] == '=') + (text[i + 2] == '=' && text[i + 3] == '=') : 0;
        uint32_t bits = 0;
        for (int k = 0; k < 4; ++k) {
            uint32_t value = 0;
            if (k < 4 - padding) {
                const char* digit = text[i + k] ? std::strchr(kDigits, text[i + k]) : nullptr;
                if (!digit) return false;
                value = uint32_t(digit - kDigits);
            }
            bits = bits << 6 | value;
        }
        if ((padding == 1 && bits & 0xff) || (padding == 2 && bits & 0xffff)) return false;  // one spelling only
        out.push_back(uint8_t(bits >> 16));
        if (padding < 2) out.push_back(uint8_t(bits >> 8));
        if (padding < 1) out.push_back(uint8_t(bits));
    }
    return true;
}

bool ParsePublicKey(std::string_view text, PublicKey& out) {
    std::vector<uint8_t> bytes;
    if (!FromBase64(text, bytes) || bytes.size() != out.size()) return false;
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return true;
}

PublicKey PublicKeyOf(const Seed& seed) {
    Seed copy = seed;  // wiped by the call
    uint8_t secret[64];
    PublicKey key;
    crypto_ed25519_key_pair(secret, key.data(), copy.data());
    crypto_wipe(secret, sizeof secret);
    return key;
}

struct Sha512::State {
    crypto_sha512_ctx context;
};
Sha512::Sha512() : state_(std::make_unique<State>()) { crypto_sha512_init(&state_->context); }
Sha512::~Sha512() = default;
void Sha512::Add(const void* data, size_t size) {
    crypto_sha512_update(&state_->context, static_cast<const uint8_t*>(data), size);
}
std::string Sha512::Hex() {
    uint8_t hash[64];
    crypto_sha512_final(&state_->context, hash);
    std::string text;
    for (uint8_t byte : hash) {
        text += "0123456789abcdef"[byte >> 4];
        text += "0123456789abcdef"[byte & 15];
    }
    return text;
}

bool ValidVersion(std::string_view text) {
    int numbers = 1, digits = 0;
    for (char c : text) {
        if (c == '.') {
            if (digits == 0 || ++numbers > 4) return false;
            digits = 0;
        } else if (c < '0' || c > '9' || ++digits > 9) {
            return false;
        }
    }
    return digits > 0;
}

int CompareVersions(std::string_view a, std::string_view b) {
    const auto x = Numbers(a), y = Numbers(b);
    return x < y ? -1 : x > y ? 1 : 0;
}

bool AllowedUrl(std::string_view url) {
    for (char c : url) {
        if (static_cast<unsigned char>(c) <= ' ' || c == '\\' || c == 0x7f) return false;
    }
    const bool secure = url.substr(0, 8) == "https://";
    if (!secure && url.substr(0, 7) != "http://") return false;
    std::string_view host = url.substr(secure ? 8 : 7);
    host = host.substr(0, host.find_first_of("/?#"));
    if (host.empty() || host.find('@') != std::string_view::npos) return false;
    if (secure) return true;
    if (host.substr(0, 5) == "[::1]") return host.size() == 5 || host[5] == ':';
    host = host.substr(0, host.find(':'));
    return host == "127.0.0.1" || host == "localhost";
}

std::string Platform() {
#if defined(_WIN32)
    const std::string system = "windows";
#elif defined(__APPLE__)
    const std::string system = "macos";
#else
    const std::string system = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    return system + "-arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return system + "-x64";
#else
    return system + "-other";
#endif
}

bool KnownPlatform(std::string_view name) {
    for (std::string_view known : {"windows-x64", "windows-arm64", "linux-x64", "linux-arm64", "macos-x64", "macos-arm64"}) {
        if (name == known) return true;
    }
    return false;
}

bool SafeName(std::string_view name) {
    if (name.empty() || name.size() > 1000) return false;
    for (size_t start = 0; start <= name.size();) {
        const size_t end = std::min(name.find('/', start), name.size());
        const std::string_view part = name.substr(start, end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ') return false;
        for (unsigned char c : part) {
            if (c < ' ' || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
        }
        std::string device(part.substr(0, part.find('.')));  // Windows' names for devices
        for (char& c : device) c = char(c >= 'a' && c <= 'z' ? c - 32 : c);
        if (device == "CON" || device == "PRN" || device == "AUX" || device == "NUL") return false;
        if (device.size() == 4 && (device.compare(0, 3, "COM") == 0 || device.compare(0, 3, "LPT") == 0) && device[3] >= '0' && device[3] <= '9') return false;
        start = end + 1;
    }
    return true;
}

std::string WriteFeed(const Feed& feed, const Seed& key) {
    nlohmann::ordered_json json = {{"app", feed.app}, {"version", feed.version}, {"notes", feed.notes}};
    json["files"] = nlohmann::ordered_json::object();
    for (const auto& [platform, file] : feed.files) {
        json["files"][platform] = {{"url", file.url}, {"size", file.size}, {"sha512", file.sha512}};
    }
    const std::string text = json.dump(2) + "\n";
    const std::string message = Signed(text);
    Seed copy = key;
    uint8_t secret[64], signature[64];
    PublicKey ignored;
    crypto_ed25519_key_pair(secret, ignored.data(), copy.data());
    crypto_ed25519_sign(signature, secret, reinterpret_cast<const uint8_t*>(message.data()), message.size());
    crypto_wipe(secret, sizeof secret);
    return std::string(kHeader) + " " + ToBase64(signature, sizeof signature) + "\n" + text;
}

Feed ReadFeed(std::string_view text, const std::vector<PublicKey>& keys, std::string_view app) {
    const size_t line = text.find('\n');
    std::vector<uint8_t> signature;
    if (line == std::string_view::npos || line <= kHeader.size() || text.substr(0, kHeader.size()) != kHeader ||
        text[kHeader.size()] != ' ' || !FromBase64(text.substr(kHeader.size() + 1, line - kHeader.size() - 1), signature) ||
        signature.size() != 64) {
        throw std::runtime_error("the release file isn't one of uniapi's (no signature on its first line)");
    }
    const std::string_view body = text.substr(line + 1);
    const std::string message = Signed(body);
    const bool genuine = std::any_of(keys.begin(), keys.end(), [&](const PublicKey& key) {
        return crypto_ed25519_check(signature.data(), key.data(), reinterpret_cast<const uint8_t*>(message.data()),
                                    message.size()) == 0;
    });
    if (!genuine) throw std::runtime_error("the release's signature is wrong: it doesn't come from this app's maker, or was changed");

    Feed feed;
    try {
        const nlohmann::json json = nlohmann::json::parse(body);
        feed.app = json.at("app").get<std::string>();
        feed.version = json.at("version").get<std::string>();
        feed.notes = json.value("notes", "");
        for (const auto& [platform, file] : json.at("files").items()) {
            if (!file.at("size").is_number_unsigned()) throw std::runtime_error("the release file can't be read: a size that isn't one");
            feed.files[platform] = {file.at("url").get<std::string>(), file.at("size").get<uint64_t>(),
                                    file.at("sha512").get<std::string>()};
        }
    } catch (const nlohmann::json::exception& e) {
        throw std::runtime_error(std::string("the release file can't be read: ") + e.what());
    }
    if (feed.app != app) throw std::runtime_error("the release is another app's (\"" + feed.app + "\")");
    if (!ValidVersion(feed.version)) throw std::runtime_error("the release's version isn't one: \"" + feed.version + "\"");
    return feed;
}

}  // namespace uniapi::updater
