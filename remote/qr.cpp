// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// QR codes for uniapi::qrSvg: what a link needs, versions 1 to 10 with bytes at level M.

#include "qr.hpp"

#include <uniapi/remote.hpp>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>

namespace uniapi::detail {

namespace {

constexpr int kVersions = 10;
// Level M, by version: all codewords, the error correction codewords of each block, the blocks.
constexpr int kCodewords[kVersions] = {26, 44, 70, 100, 134, 172, 196, 242, 292, 346};
constexpr int kCorrection[kVersions] = {10, 16, 26, 18, 24, 16, 18, 22, 22, 26};
constexpr int kBlocks[kVersions] = {1, 1, 1, 2, 2, 4, 4, 4, 5, 5};
// The alignment patterns' centres besides the first, 6 (0: none).
constexpr int kAlignment[kVersions][2] = {{0, 0},  {18, 0}, {22, 0},  {26, 0},  {30, 0},
                                          {34, 0}, {22, 38}, {24, 42}, {26, 46}, {28, 50}};

// A product in GF(256) modulo x^8 + x^4 + x^3 + x^2 + 1.
uint8_t Multiply(uint8_t a, uint8_t b) {
    unsigned product = 0;
    for (int bit = 7; bit >= 0; --bit) {
        product = product << 1 ^ (product >> 7) * 0x11Du;
        if (b >> bit & 1) product ^= a;
    }
    return uint8_t(product);
}

// The Reed-Solomon codewords of a block: the remainder by (x - 1)(x - 2)(x - 4)...
std::vector<uint8_t> Correction(const std::vector<uint8_t>& data, int count) {
    std::vector<uint8_t> divisor(size_t(count), 0);
    divisor.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < count; ++i) {
        for (size_t j = 0; j < divisor.size(); ++j) {
            divisor[j] = Multiply(divisor[j], root);
            if (j + 1 < divisor.size()) divisor[j] ^= divisor[j + 1];
        }
        root = Multiply(root, 2);
    }
    std::vector<uint8_t> rest(size_t(count), 0);
    for (uint8_t byte : data) {
        const uint8_t factor = byte ^ rest.front();
        rest.erase(rest.begin());
        rest.push_back(0);
        for (size_t i = 0; i < rest.size(); ++i) rest[i] ^= Multiply(divisor[i], factor);
    }
    return rest;
}

class Code {
public:
    explicit Code(int version) : version_(version), size_(17 + 4 * version) {
        dark_.assign(size_t(size_), std::vector<bool>(size_t(size_), false));
        fixed_ = dark_;
        for (int i = 0; i < size_; ++i) {  // the timing patterns
            Fix(6, i, i % 2 == 0);
            Fix(i, 6, i % 2 == 0);
        }
        Finder(3, 3);
        Finder(size_ - 4, 3);
        Finder(3, size_ - 4);
        const int* centres = kAlignment[version - 1];
        const int all[3] = {6, centres[0], centres[1]};
        const int last = centres[1] ? 2 : centres[0] ? 1 : 0;
        for (int i = 0; i <= last; ++i) {
            for (int j = 0; j <= last; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == last) || (i == last && j == 0)) continue;  // the finders'
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        Fix(all[i] + dx, all[j] + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
                    }
                }
            }
        }
        Format(0);  // its place, for now
        if (version >= 7) Version();
    }

    // The codewords, in pairs of columns from the right, up and down in turn.
    void Fill(const std::vector<uint8_t>& words) {
        size_t bit = 0;
        for (int right = size_ - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int step = 0; step < size_; ++step) {
                const int y = (right + 1) / 2 % 2 == 0 ? size_ - 1 - step : step;
                for (int x = right; x > right - 2; --x) {
                    if (fixed_[size_t(y)][size_t(x)] || bit >= words.size() * 8) continue;
                    dark_[size_t(y)][size_t(x)] = words[bit / 8] >> (7 - bit % 8) & 1;
                    ++bit;
                }
            }
        }
    }

    // With the mask that gives the fewest of what readers have trouble with.
    std::vector<std::vector<bool>> Masked() {
        int best = 0, least = INT_MAX;
        for (int mask = 0; mask < 8; ++mask) {
            Mask(mask);
            Format(mask);
            const int penalty = Penalty();
            if (penalty < least) {
                least = penalty;
                best = mask;
            }
            Mask(mask);  // off again
        }
        Mask(best);
        Format(best);
        return dark_;
    }

private:
    void Fix(int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= size_ || y >= size_) return;
        dark_[size_t(y)][size_t(x)] = dark;
        fixed_[size_t(y)][size_t(x)] = true;
    }

    void Finder(int x, int y) {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int ring = std::max(std::abs(dx), std::abs(dy));
                Fix(x + dx, y + dy, ring != 2 && ring != 4);
            }
        }
    }

    void Format(int mask) {
        const int data = 0 << 3 | mask;  // level M: 00
        int rest = data;
        for (int i = 0; i < 10; ++i) rest = rest << 1 ^ (rest >> 9) * 0x537;
        const int bits = (data << 10 | rest) ^ 0x5412;
        const auto bit = [&](int i) { return (bits >> i & 1) != 0; };
        for (int i = 0; i <= 5; ++i) Fix(8, i, bit(i));
        Fix(8, 7, bit(6));
        Fix(8, 8, bit(7));
        Fix(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) Fix(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i) Fix(size_ - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i) Fix(8, size_ - 15 + i, bit(i));
        Fix(8, size_ - 8, true);
    }

    void Version() {
        int rest = version_;
        for (int i = 0; i < 12; ++i) rest = rest << 1 ^ (rest >> 11) * 0x1F25;
        const int bits = version_ << 12 | rest;
        for (int i = 0; i < 18; ++i) {
            const bool dark = (bits >> i & 1) != 0;
            Fix(size_ - 11 + i % 3, i / 3, dark);
            Fix(i / 3, size_ - 11 + i % 3, dark);
        }
    }

    void Mask(int mask) {
        for (int y = 0; y < size_; ++y) {
            for (int x = 0; x < size_; ++x) {
                if (fixed_[size_t(y)][size_t(x)]) continue;
                bool flip = false;
                switch (mask) {
                case 0: flip = (x + y) % 2 == 0; break;
                case 1: flip = y % 2 == 0; break;
                case 2: flip = x % 3 == 0; break;
                case 3: flip = (x + y) % 3 == 0; break;
                case 4: flip = (x / 3 + y / 2) % 2 == 0; break;
                case 5: flip = x * y % 2 + x * y % 3 == 0; break;
                case 6: flip = (x * y % 2 + x * y % 3) % 2 == 0; break;
                case 7: flip = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (flip) dark_[size_t(y)][size_t(x)] = !dark_[size_t(y)][size_t(x)];
            }
        }
    }

    int Penalty() const {
        const auto at = [&](int x, int y) { return bool(dark_[size_t(y)][size_t(x)]); };
        int penalty = 0, dark = 0;
        for (int way = 0; way < 2; ++way) {  // rows, then columns
            for (int line = 0; line < size_; ++line) {
                const auto on = [&](int i) { return way ? at(line, i) : at(i, line); };
                int run = 0;
                for (int i = 0; i < size_; ++i) {
                    run = i > 0 && on(i) == on(i - 1) ? run + 1 : 1;
                    if (run == 5) penalty += 3;
                    if (run > 5) ++penalty;
                }
                // What looks like a finder pattern: 1011101 with four light ones before or after.
                for (int i = 0; i + 11 <= size_; ++i) {
                    int bits = 0;
                    for (int j = 0; j < 11; ++j) bits = bits << 1 | int(on(i + j));
                    if (bits == 0x05D || bits == 0x5D0) penalty += 40;
                }
            }
        }
        for (int y = 0; y < size_; ++y) {
            for (int x = 0; x < size_; ++x) {
                dark += at(x, y);
                if (x + 1 < size_ && y + 1 < size_ && at(x, y) == at(x + 1, y) && at(x, y) == at(x, y + 1) &&
                    at(x, y) == at(x + 1, y + 1)) {
                    penalty += 3;
                }
            }
        }
        return penalty + std::abs(dark * 20 - size_ * size_ * 10) / (size_ * size_) * 10;
    }

    int version_;
    int size_;
    std::vector<std::vector<bool>> dark_;   // [y][x]
    std::vector<std::vector<bool>> fixed_;  // no data there
};

}  // namespace

std::vector<std::vector<bool>> QrModules(const std::string& text) {
    int version = 1;
    size_t room = 0;  // data codewords
    for (;; ++version) {
        if (version > kVersions) throw std::length_error("the text is too long for a QR code");
        room = size_t(kCodewords[version - 1] - kCorrection[version - 1] * kBlocks[version - 1]);
        if (text.size() + (version < 10 ? 2 : 3) <= room) break;
    }
    std::vector<bool> bits;
    const auto put = [&](unsigned value, int count) {
        for (int i = count - 1; i >= 0; --i) bits.push_back((value >> i & 1) != 0);
    };
    put(4, 4);  // bytes
    put(unsigned(text.size()), version < 10 ? 8 : 16);
    for (char c : text) put(uint8_t(c), 8);
    for (int i = 0; i < 4 && bits.size() < room * 8; ++i) bits.push_back(false);
    while (bits.size() % 8) bits.push_back(false);
    std::vector<uint8_t> data(bits.size() / 8, 0);
    for (size_t i = 0; i < bits.size(); ++i) data[i / 8] = uint8_t(data[i / 8] | int(bits[i]) << (7 - i % 8));
    for (bool first = true; data.size() < room; first = !first) data.push_back(first ? 0xEC : 0x11);

    // In blocks, the later ones a codeword longer where it doesn't divide, and interleaved.
    const size_t count = size_t(kBlocks[version - 1]);
    const size_t shorter = count - room % count, length = room / count;
    std::vector<std::vector<uint8_t>> blocks, corrections;
    for (size_t i = 0, start = 0; i < count; ++i) {
        const size_t size = length + (i >= shorter ? 1 : 0);
        blocks.emplace_back(data.begin() + std::ptrdiff_t(start), data.begin() + std::ptrdiff_t(start + size));
        corrections.push_back(Correction(blocks.back(), kCorrection[version - 1]));
        start += size;
    }
    std::vector<uint8_t> words;
    for (const auto* part : {&blocks, &corrections}) {
        for (size_t i = 0; i < part->back().size(); ++i) {
            for (const auto& block : *part) {
                if (i < block.size()) words.push_back(block[i]);
            }
        }
    }
    Code code(version);
    code.Fill(words);
    return code.Masked();
}

}  // namespace uniapi::detail

namespace uniapi {

std::string qrSvg(const std::string& text) {
    const auto modules = detail::QrModules(text);
    constexpr size_t kQuiet = 4;  // the light border readers need
    const std::string side = std::to_string(modules.size() + 2 * kQuiet);
    std::string path;
    for (size_t y = 0; y < modules.size(); ++y) {
        for (size_t x = 0; x < modules.size(); ++x) {
            if (!modules[y][x]) continue;
            size_t run = 1;
            while (x + run < modules.size() && modules[y][x + run]) ++run;
            path += "M" + std::to_string(x + kQuiet) + " " + std::to_string(y + kQuiet) + "h" + std::to_string(run) +
                    "v1h-" + std::to_string(run) + "z";
            x += run;
        }
    }
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + side + " " + side +
           "\" shape-rendering=\"crispEdges\"><path fill=\"#fff\" d=\"M0 0h" + side + "v" + side + "H0z\"/><path d=\"" +
           path + "\"/></svg>";
}

}  // namespace uniapi
