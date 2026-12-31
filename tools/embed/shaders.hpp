// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// Minifies shader files: GLSL (WebGL) and WGSL (WebGPU). Comments go, and the whitespace that
// nothing needs; every name stays, because pages look uniforms and attributes up by name. A
// line that starts with # (#version, #define, #include...) stays a line of its own.
// Go's internal/shaders is the same, to the byte: tests/embed/shaders holds both to it.

#ifndef UNIAPI_EMBED_SHADERS_HPP
#define UNIAPI_EMBED_SHADERS_HPP

#include <cstring>
#include <string>

namespace shaders {

inline bool Word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           static_cast<unsigned char>(c) >= 0x80;
}

inline bool Operator(char c) { return c != '\0' && std::strchr("+-*/%&|^!=<>~", c) != nullptr; }

// Whether whitespace between a and b has to stay (as one space): without it two words, or two
// operators ("a - -b", "a / *p"), would read as one, or "0x1e -1" as an exponent.
inline bool Apart(char a, char b) {
    return (Word(a) && Word(b)) || (Operator(a) && Operator(b)) ||
           ((a == 'e' || a == 'E' || a == 'p' || a == 'P') && (b == '+' || b == '-'));
}

// The length of the line end at i ("\n", "\r\n" or "\r"); 0 if there is none.
inline size_t LineEnd(const std::string& in, size_t i) {
    if (i >= in.size()) return 0;
    if (in[i] == '\n') return 1;
    if (in[i] == '\r') return i + 1 < in.size() && in[i + 1] == '\n' ? 2 : 1;
    return 0;
}

// Moves i past the comment that starts there (WGSL's /* */ nest, GLSL's don't); a // comment's
// line end stays. False if it has no end, or if a \ would carry it to the next line, which
// GLSL's versions read differently.
inline bool SkipComment(const std::string& in, size_t& i, bool wgsl) {
    if (in[i + 1] == '/') {
        while (i < in.size() && !LineEnd(in, i)) ++i;
        return i >= in.size() || in[i - 1] != '\\';
    }
    int depth = 1;
    for (i += 2; i + 1 < in.size(); ++i) {
        if (in[i] == '*' && in[i + 1] == '/') {
            ++i;
            if (--depth == 0) {
                ++i;
                return true;
            }
        } else if (wgsl && in[i] == '/' && in[i + 1] == '*') {
            ++i;
            ++depth;
        }
    }
    return false;
}

// Minifies `in` into `out`. False if the text has something it can't be sure of (a placeholder
// such as {{name}} or ${name}, a quote or a # in the middle of a line, a comment without an end,
// a byte order mark...): then the file is to stay as it is.
inline bool Minify(const std::string& in, bool wgsl, std::string& out) {
    out.clear();
    if (in.find('\0') != std::string::npos || in.find("{{") != std::string::npos || in.compare(0, 3, "\xEF\xBB\xBF") == 0) return false;
    for (const char* odd : {"\v", "\f", "\xC2\x85", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\x8E", "\xE2\x80\x8F"}) {
        if (in.find(odd) != std::string::npos) return false;  // whitespace or line ends to WGSL
    }
    bool lineStart = true;   // nothing but whitespace and comments on this line so far
    bool gap = false;        // whitespace or a comment since the last token
    bool directive = false;  // the last thing written was a # line
    // What a file starts and ends with stays a line end: pages join files.
    auto separate = [&](char next) {
        if (directive || (out.empty() && gap)) out += '\n';
        else if (gap && !out.empty() && Apart(out.back(), next)) out += ' ';
        gap = directive = false;
    };
    size_t i = 0;
    while (i < in.size()) {
        const char c = in[i];
        if (c == ' ' || c == '\t' || LineEnd(in, i)) {
            if (c != ' ' && c != '\t') lineStart = true;
            gap = true;
            ++i;
        } else if (c == '/' && i + 1 < in.size() && (in[i + 1] == '/' || in[i + 1] == '*')) {
            if (!SkipComment(in, i, wgsl)) return false;
            gap = true;
        } else if (c == '#') {
            if (!lineStart) return false;
            std::string line;
            bool space = false;
            while (i < in.size() && !LineEnd(in, i)) {
                const char d = in[i];
                if (d == '\\' && LineEnd(in, i + 1)) {  // the line goes on in the next
                    i += 1 + LineEnd(in, i + 1);
                    // A / and a * that would meet as a comment's start or end.
                    if (!space && !line.empty() && (line.back() == '/' || line.back() == '*') && i < in.size() && (in[i] == '/' || in[i] == '*')) return false;
                } else if (d == ' ' || d == '\t') {
                    space = true;
                    ++i;
                } else if (d == '/' && i + 1 < in.size() && (in[i + 1] == '/' || in[i + 1] == '*')) {
                    if (!SkipComment(in, i, wgsl)) return false;
                    space = true;
                } else {
                    if (space && line != "#") line += ' ';
                    space = false;
                    size_t end = i + 1;
                    if (d == '"' || d == '\'') {  // a quoted name stays whole, if it ends on this line
                        while (end < in.size() && !LineEnd(in, end) && in[end] != d) ++end;
                        end = end < in.size() && in[end] == d ? end + 1 : i + 1;
                    }
                    line.append(in, i, end - i);
                    i = end;
                }
            }
            // A \ with a space after it: without the space it would take the next line in.
            if (line.back() == '\\') return false;
            if (!out.empty() || (gap && line.compare(0, 8, "#version") != 0)) out += '\n';  // #version has to be first
            out += line;
            gap = false;
            directive = true;
        } else {
            if (c == '"' || c == '\'' || c == '`' || c == '$' || c == '\\') return false;
            separate(c);
            out += c;
            lineStart = false;
            ++i;
        }
    }
    if (gap) out += '\n';
    return true;
}

}  // namespace shaders

#endif
