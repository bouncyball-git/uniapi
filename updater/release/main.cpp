// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// uniapi-release: makes what an app's updater downloads (see uniapi/updater.hpp): a zip for each
// system, and the signed file that announces them. It opens no connection: what it makes is put
// on a web server by hand (or a script).

#include "../feed.hpp"

#include <miniz.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace uniapi::updater;

namespace {

constexpr char kUsage[] =
    "uniapi-release: makes signed releases for uniapi's updater\n"
    "\n"
    "  uniapi-release key <file>\n"
    "      Makes a key pair: the private key into <file> (which must not exist), the public key,\n"
    "      for the app, on the screen. Keep the file to yourself, and a copy of it safe: without it\n"
    "      no installed copy of the app can be updated any more.\n"
    "  uniapi-release public <file>\n"
    "      Shows the public key of a private key's file again.\n"
    "  uniapi-release make --id <app id> --version <version> --url <address> --key <file>\n"
    "                      [--notes <text file>] [--out <folder>] <platform>=<folder or program>...\n"
    "      Makes update.json and a zip for each platform in <folder> (default: this one). Put them\n"
    "      at <address>. A folder is the installed app: what cmake --install wrote, or an .app.\n"
    "      Platforms: linux-x64, linux-arm64, windows-x64, windows-arm64, macos-x64, macos-arm64.\n"
    "  uniapi-release check --id <app id> --public <public key> <update.json>\n"
    "      Reads a release file as the app would, and shows what is in it.\n";

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void Random(uint8_t* out, size_t size) {
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, out, ULONG(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) throw Failure("no random numbers from the system");
#else
    std::ifstream in("/dev/urandom", std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(out), std::streamsize(size))) throw Failure("no random numbers from the system");
#endif
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in || fs::is_directory(path)) throw Failure("can't read " + path.string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void WriteAll(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), std::streamsize(data.size()));
    out.close();
    if (!out) throw Failure("can't write " + path.string());
}

constexpr std::string_view kKeyLine = "uniapi-private-key-1 ";

Seed ReadKey(const fs::path& path) {
    std::string text = ReadAll(path);
    text = text.substr(0, text.find_first_of("\r\n"));
    std::vector<uint8_t> bytes;
    Seed seed;
    if (text.rfind(kKeyLine, 0) != 0 || !FromBase64(std::string_view(text).substr(kKeyLine.size()), bytes) || bytes.size() != seed.size()) {
        throw Failure(path.string() + " isn't a private key of uniapi-release");
    }
    std::copy(bytes.begin(), bytes.end(), seed.begin());
    return seed;
}

void MakeKey(const fs::path& path) {
    Seed seed;
    Random(seed.data(), seed.size());
    const std::string text = std::string(kKeyLine) + ToBase64(seed.data(), seed.size()) + "\n";
#ifdef _WIN32
    if (fs::exists(path)) throw Failure(path.string() + " is there already: a key is never written over");
    WriteAll(path, text);
#else
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);  // the owner's alone
    if (fd < 0) throw Failure(errno == EEXIST ? path.string() + " is there already: a key is never written over" : "can't write " + path.string());
    const bool written = write(fd, text.data(), text.size()) == ssize_t(text.size()) && fsync(fd) == 0;
    close(fd);
    if (!written) throw Failure("can't write " + path.string());
#endif
    const PublicKey key = PublicKeyOf(seed);
    std::fprintf(stderr, "The private key is in %s. Keep it secret, and a copy of it safe.\nThe public key, for the app:\n", path.string().c_str());
    std::printf("%s\n", ToBase64(key.data(), key.size()).c_str());
}

// --- The zip ---------------------------------------------------------------------------------

void Put16(std::string& out, uint32_t v) {
    out += char(v & 255);
    out += char(v >> 8 & 255);
}
void Put32(std::string& out, uint32_t v) {
    Put16(out, v & 0xffff);
    Put16(out, v >> 16);
}

class Zip {
public:
    void Add(const std::string& name, const std::string& data, bool executable) {
        if (!SafeName(name)) throw Failure("a file name that doesn't work on every system: " + name);
        if (data.size() >= 0xffffffff) throw Failure(name + " is too big (4 GB at most)");
        size_t packedSize = 0;
        // 0x...: zlib's best ratio, raw deflate.
        void* packed = tdefl_compress_mem_to_heap(data.data(), data.size(), &packedSize,
                                                  int(tdefl_create_comp_flags_from_zip_params(MZ_BEST_COMPRESSION, -MZ_DEFAULT_WINDOW_BITS, MZ_DEFAULT_STRATEGY)));
        const bool deflated = packed && packedSize < data.size();
        const std::string_view body = deflated ? std::string_view(static_cast<char*>(packed), packedSize) : std::string_view(data);
        std::string common;  // the fields the file's head and the list share
        Put16(common, 20);      // needs version 2.0
        Put16(common, 0x0800);  // names in UTF-8
        Put16(common, deflated ? 8 : 0);
        Put16(common, 0);       // the time and date: none, so the same files make the same zip
        Put16(common, 0x21);    // 1 January 1980
        Put32(common, uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(data.data()), data.size())));
        Put32(common, uint32_t(body.size()));
        Put32(common, uint32_t(data.size()));
        Put16(common, uint32_t(name.size()));
        Put16(common, 0);  // no extra field
        const size_t at = out_.size();
        Put32(out_, 0x04034b50);
        out_ += common + name;
        out_ += body;
        mz_free(packed);
        if (out_.size() >= 0xffffffff) throw Failure("the archive is too big (4 GB at most)");
        Put32(list_, 0x02014b50);
        Put16(list_, 3 << 8 | 20);  // from a Unix system: the mode below counts
        list_ += common;
        Put16(list_, 0);  // no comment
        Put16(list_, 0);  // disk 0
        Put16(list_, 0);
        Put32(list_, (executable ? 0100755u : 0100644u) << 16);
        Put32(list_, uint32_t(at));
        list_ += name;
        if (++count_ >= 0xffff) throw Failure("too many files (65,534 at most)");
    }
    std::string Finish() {
        const size_t start = out_.size(), size = list_.size();
        if (start + size >= 0xffffffff) throw Failure("the archive is too big (4 GB at most)");
        out_ += list_;
        Put32(out_, 0x06054b50);
        Put32(out_, 0);  // one disk
        Put16(out_, count_);
        Put16(out_, count_);
        Put32(out_, uint32_t(size));
        Put32(out_, uint32_t(start));
        Put16(out_, 0);
        return std::move(out_);
    }

private:
    std::string out_, list_;
    uint32_t count_ = 0;
};

bool Executable(const fs::path& path, const std::string& data) {
#ifdef _WIN32
    (void)path;
    // Windows' disks don't know: an ELF or Mach-O program, or a script.
    return data.rfind("\x7f" "ELF", 0) == 0 || data.rfind("\xcf\xfa\xed\xfe", 0) == 0 || data.rfind("\xca\xfe\xba\xbe", 0) == 0 || data.rfind("#!", 0) == 0;
#else
    (void)data;
    return access(path.c_str(), X_OK) == 0;
#endif
}

std::string Pack(const fs::path& source) {
    Zip zip;
    const fs::path clean = fs::absolute(source).lexically_normal();
    if (fs::is_regular_file(clean)) {
        const std::string data = ReadAll(clean);
        zip.Add(clean.filename().u8string(), data, Executable(clean, data));
        return zip.Finish();
    }
    if (!fs::is_directory(clean)) throw Failure("no folder or program: " + source.string());
    fs::path top = clean.has_filename() ? clean : clean.parent_path();  // "dist/" is "dist"
    if (top.extension() == ".app") top = top.parent_path();  // the bundle itself is part of the names
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(clean)) {
        if (entry.is_symlink()) throw Failure("a link can't be part of a release: " + entry.path().string());
        if (entry.is_regular_file()) files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        const std::string name = file.lexically_relative(top).generic_u8string();
        // Written for the place it was installed to (its Exec is a full path): the one the person
        // has says where theirs is.
        if (name.rfind("share/applications/", 0) == 0) {
            std::fprintf(stderr, "left out: %s (the installed one stays)\n", name.c_str());
            continue;
        }
        const std::string data = ReadAll(file);
        zip.Add(name, data, Executable(file, data));
    }
    return zip.Finish();
}

// --- The commands ------------------------------------------------------------------------------

struct Arguments {
    std::map<std::string, std::string> options;
    std::vector<std::string> rest;

    Arguments(int argc, char** argv, const std::vector<std::string>& known) {
        for (int i = 2; i < argc; ++i) {
            const std::string text = argv[i];
            if (text.rfind("--", 0) != 0) {
                rest.push_back(text);
                continue;
            }
            const std::string name = text.substr(2);
            if (std::find(known.begin(), known.end(), name) == known.end()) throw Failure("unknown option " + text);
            if (i + 1 >= argc) throw Failure(text + " needs a value");
            options[name] = argv[++i];
        }
    }
    std::string Need(const std::string& name) const {
        const auto it = options.find(name);
        if (it == options.end() || it->second.empty()) throw Failure("--" + name + " is missing");
        return it->second;
    }
    std::string Get(const std::string& name, const std::string& otherwise) const {
        const auto it = options.find(name);
        return it == options.end() ? otherwise : it->second;
    }
};

void Make(const Arguments& arguments) {
    Feed feed;
    feed.app = arguments.Need("id");
    feed.version = arguments.Need("version");
    if (!ValidVersion(feed.version)) throw Failure("a version is one to four numbers (1.4.0), not " + feed.version);
    std::string url = arguments.Need("url");
    if (url.back() != '/') url += '/';
    if (!AllowedUrl(url)) throw Failure("the address must start with https://");
    const Seed key = ReadKey(arguments.Need("key"));
    if (!arguments.Get("notes", "").empty()) feed.notes = ReadAll(arguments.Get("notes", ""));
    const fs::path out = arguments.Get("out", ".");
    fs::create_directories(out);
    if (arguments.rest.empty()) throw Failure("nothing to release: give <platform>=<folder or program>");

    const std::string name = feed.app.substr(feed.app.rfind('.') + 1);
    for (const std::string& text : arguments.rest) {
        const size_t equals = text.find('=');
        const std::string platform = text.substr(0, equals);
        if (equals == std::string::npos || !KnownPlatform(platform)) throw Failure("not <platform>=<folder or program>: " + text);
        if (feed.files.count(platform)) throw Failure(platform + " is given twice");
        const std::string zip = Pack(text.substr(equals + 1));
        const std::string file = name + "-" + feed.version + "-" + platform + ".zip";
        if (!SafeName(file) || !AllowedUrl(url + file)) throw Failure("the app's id can't be part of a file's name: " + feed.app);
        WriteAll(out / file, zip);
        Sha512 hash;
        hash.Add(zip.data(), zip.size());
        feed.files[platform] = {url + file, zip.size(), hash.Hex()};
        std::printf("%s (%zu bytes)\n", (out / file).string().c_str(), zip.size());
    }
    // Read back as an app would before it is written.
    const std::string text = WriteFeed(feed, key);
    ReadFeed(text, {PublicKeyOf(key)}, feed.app);
    WriteAll(out / "update.json", text);
    std::printf("%s\n", (out / "update.json").string().c_str());
}

void Check(const Arguments& arguments) {
    PublicKey key;
    if (!ParsePublicKey(arguments.Need("public"), key)) throw Failure("--public isn't a public key");
    if (arguments.rest.size() != 1) throw Failure("give one release file");
    const Feed feed = ReadFeed(ReadAll(arguments.rest[0]), {key}, arguments.Need("id"));
    std::printf("%s %s, the signature is right\n", feed.app.c_str(), feed.version.c_str());
    for (const auto& [platform, file] : feed.files) std::printf("  %s: %s (%llu bytes)\n", platform.c_str(), file.url.c_str(), static_cast<unsigned long long>(file.size));
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 1 ? argv[1] : "";
    try {
        if (command == "key" && argc == 3) {
            MakeKey(argv[2]);
        } else if (command == "public" && argc == 3) {
            const PublicKey key = PublicKeyOf(ReadKey(argv[2]));
            std::printf("%s\n", ToBase64(key.data(), key.size()).c_str());
        } else if (command == "make") {
            Make(Arguments(argc, argv, {"id", "version", "url", "key", "notes", "out"}));
        } else if (command == "check") {
            Check(Arguments(argc, argv, {"id", "public"}));
        } else {
            std::fputs(kUsage, command == "help" || command == "--help" ? stdout : stderr);
            return command == "help" || command == "--help" ? 0 : 2;
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "uniapi-release: %s\n", e.what());
        return 1;
    }
}
