// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater without a window: what counts as a release, unpacking, and the swap, with the
// process ended before every single change it makes to the disk (an exception nothing catches: from
// there on nothing more is done). The files in files/ are made by
// files/make.py, without uniapi's code. Exits with 0 when every check passes.

#include "disk.hpp"
#include "feed.hpp"
#include "install.hpp"
#include "unzip.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace uniapi::updater;

namespace {

int passed = 0, failed = 0;

void Check(const std::string& name, bool ok, const std::string& detail = {}) {
    ok ? ++passed : ++failed;
    std::printf("%s%s%s\n", ok ? "  pass  " : "  FAIL  ", name.c_str(), (ok || detail.empty() ? "" : ": " + detail).c_str());
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
void WriteAll(const fs::path& path, const std::string& data) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << data;
}
// Every file under a folder, with its content.
std::map<std::string, std::string> Tree(const fs::path& folder) {
    std::map<std::string, std::string> files;
    std::error_code error;
    for (const auto& entry : fs::recursive_directory_iterator(folder, error)) {
        if (entry.is_regular_file()) files[entry.path().lexically_relative(folder).generic_u8string()] = ReadAll(entry.path());
    }
    return files;
}

void Texts() {
    const std::vector<uint8_t> bytes = {0, 255, 16, 131, 7};
    bool all = true;
    for (size_t n = 0; n <= bytes.size(); ++n) {
        std::vector<uint8_t> back;
        const std::string text = ToBase64(bytes.data(), n);
        all = all && FromBase64(text, back) && back == std::vector<uint8_t>(bytes.begin(), bytes.begin() + long(n));
    }
    Check("base64 comes back whole", all);
    std::vector<uint8_t> out;
    all = true;
    for (const char* text : {"A", "AA", "AAA", "AA=A", "A===", "====", "AA==AAAA", "AB==", "AAB=", "AA A", "AAA\n", "AA-_"}) {
        if (FromBase64(text, out)) all = false, std::printf("    taken: %s\n", text);
    }
    Check("text that isn't base64 is refused", all);

    all = true;
    for (const char* text : {"1", "1.4", "0.0.1", "1.4.0.2", "999999999.0"}) all = all && ValidVersion(text);
    for (const char* text : {"", ".", "1.", ".1", "1..2", "1.2.3.4.5", "v1", "1.4-beta", "1 .2", "-1", "1234567890"}) all = all && !ValidVersion(text);
    Check("what a version is", all);
    Check("versions compare as numbers", CompareVersions("1.10", "1.9") > 0 && CompareVersions("1.4", "1.4.0") == 0 &&
          CompareVersions("1.4", "1.4.0.1") < 0 && CompareVersions("2", "1.99.99") > 0 && CompareVersions("01.4", "1.4") == 0);

    all = true;
    for (const char* url : {"https://example.org/a", "https://example.org:8443/a?b=c", "http://127.0.0.1:80/a", "http://localhost/a", "http://[::1]:9/a"}) {
        if (!AllowedUrl(url)) all = false, std::printf("    refused: %s\n", url);
    }
    for (const char* url : {"", "example.org", "http://example.org/a", "ftp://example.org/a", "file:///etc/passwd", "https://", "https:///a",
                            "http://localhost.example.org/", "http://127.0.0.1.example.org/", "http://127.0.0.1@example.org/", "https://a@example.org/",
                            "http://[::1].example.org/", "http://localhost\\@example.org/", "https://example.org/a b", "https://example.org/\n", "HTTP://example.org/"}) {
        if (AllowedUrl(url)) all = false, std::printf("    taken: %s\n", url);
    }
    Check("only https, and this machine itself", all);

    Sha512 hash;  // the standard's example, in two pieces
    hash.Add("a", 1);
    hash.Add("bc", 2);
    Check("SHA-512", hash.Hex() == "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
}

void Files(const fs::path& files, const fs::path& scratch) {
    const auto expect = nlohmann::json::parse(ReadAll(files / "expect.json"));
    const std::string app = expect.at("app").get<std::string>();
    std::vector<PublicKey> keys;
    for (const auto& text : expect.at("keys")) {
        PublicKey key{};
        Check("a public key is read", ParsePublicKey(text.get<std::string>(), key));
        keys.push_back(key);
    }
    Seed seed;
    seed.fill(1);
    Check("a private key gives the public key Python gives", PublicKeyOf(seed) == keys.at(0));

    auto judge = [](const std::string& name, const std::string& want, const std::string& got) {
        Check(name + (want.empty() ? " is taken" : " is refused"), want.empty() ? got.empty() : got.find(want) != std::string::npos,
              got.empty() ? "it was taken" : got);
    };
    for (const auto& [name, want] : expect.at("feeds").items()) {
        std::string got;
        try {
            const Feed feed = ReadFeed(ReadAll(files / name), keys, app);
            if (feed.version != "1.4.0" || feed.files.at("linux-x64").size != 1234 || feed.files.at("linux-x64").sha512.size() != 128) got = "read wrongly";
            if (name == "good.feed" && feed.notes != "Größer, 速い & \"better\"\n") got = "its notes are read wrongly";
        } catch (const std::exception& e) {
            got = e.what();
        }
        judge(name, want.get<std::string>(), got);
    }
    // Any single byte changed.
    const std::string good = ReadAll(files / "good.feed");
    int taken = 0;
    for (size_t i = 0; i < good.size(); ++i) {
        std::string changed = good;
        changed[i] = char(changed[i] ^ 1);
        try {
            ReadFeed(changed, keys, app);
            ++taken;
            std::printf("    taken with byte %zu changed\n", i);
        } catch (const std::exception&) {
        }
    }
    Check("a release with any one byte changed is refused", taken == 0);

    Feed feed{app, "2.0", "notes\n\"é\"", {{"linux-x64", {"https://example.org/a.zip", 5, std::string(128, 'a')}}}};
    const Feed back = ReadFeed(WriteFeed(feed, seed), keys, app);
    Check("a release written is read back", back.version == "2.0" && back.notes == feed.notes && back.files.at("linux-x64").size == 5);

    const std::atomic<bool> go{false}, cancel{true};
    for (const auto& [name, want] : expect.at("zips").items()) {
        const fs::path to = scratch / "zips" / name / "in" / "side";
        std::string got;
        try {
            Unzip(files / name, to, go);
        } catch (const std::exception& e) {
            got = e.what();
        }
        judge(name, want.get<std::string>(), got);
        for (const auto& [file, data] : Tree(scratch / "zips" / name)) {
            if (file.rfind("in/side/", 0) != 0) Check(name + " writes nothing elsewhere", false, file);
        }
        if (name == "good.zip" && got.empty()) {
            auto tree = Tree(to);
            const std::string& big = tree["lib/mixer/big.txt"];
            Check("its files are whole", tree.size() == 4 && tree["bin/mixer"] == "#!/bin/sh\necho mixer\n" && tree["lib/mixer/größe.txt"] == "stored" &&
                  tree["lib/mixer/empty"].empty() && big.size() == 318890 && big.substr(big.size() - 11) == "line 29999\n", std::to_string(big.size()));
#ifndef _WIN32
            Check("its program can be run, its data can't", access((to / "bin/mixer").c_str(), X_OK) == 0 && access((to / "lib/mixer/big.txt").c_str(), X_OK) != 0);
#endif
        }
    }
    try {
        Unzip(files / "good.zip", scratch / "cancelled", cancel);
        Check("unpacking can be cancelled", false);
    } catch (const std::exception& e) {
        Check("unpacking can be cancelled", std::string(e.what()) == "cancelled", e.what());
    }
}

// --- The swap ----------------------------------------------------------------------------------

using Files_ = std::map<std::string, std::string>;
const Files_ kOld = {{"bin/mixer", "old program"}, {"lib/mixer/ext.so", "old ext"}, {"lib/mixer/same", "same"}, {"lib/mixer/theirs", "the person's"}};
const Files_ kRelease = {{"bin/mixer", "new program"}, {"lib/mixer/ext.so", "new ext"}, {"lib/mixer/same", "same"}, {"lib/mixer/more/added", "added"}};

struct Place {
    fs::path root, program, folder;
    State state;

    explicit Place(const fs::path& at) : root(at), program(at / "bin" / "mixer"), folder(UpdateFolder(program)) {
        fs::remove_all(root);
        for (const auto& [name, data] : kOld) WriteAll(root / name, data);
        std::vector<std::string> names;
        for (const auto& [name, data] : kRelease) {
            WriteAll(folder / "new" / name, data);
            names.push_back(name);
        }
        state = Plan(folder, program, names, "1.0", "1.1");
    }
    Files_ Installed() const {
        Files_ files;
        for (auto& [name, data] : Tree(root)) {
            if (name.rfind("bin/.mixer.update/", 0) != 0) files[name] = data;
        }
        return files;
    }
};

Files_ New() {
    Files_ files = kRelease;
    files["lib/mixer/theirs"] = "the person's";  // not in the release: left alone
    return files;
}

// The process ends here. Not a std::exception: the installer doesn't catch it.
struct Ended {};

// Runs fn up to the change number `at` (counted from 0). True if it got that far.
bool EndedBefore(int at, const std::function<void(const Step&)>& fn) {
    int count = 0;
    try {
        fn([&] {
            if (count++ == at) throw Ended();
        });
    } catch (const Ended&) {
        return true;
    } catch (const std::exception& e) {
        Check("a process of the swap", false, e.what());
    }
    return false;
}

void Swap(const fs::path& scratch) {
    const fs::path at = scratch / "app";
    {
        Place place(at);
        Check("planned: the program last, the root found", place.state.files.back().name == "bin/mixer" && place.state.root == at.u8string());
        Check("installed", Install(place.folder, place.state) && place.state.state == "installed" && place.Installed() == New());
        State read;
        Check("and noted", ReadState(place.folder, read) && read.state == "installed" && read.to == "1.1" && read.files.size() == 4);
        Restore(place.folder, read);
        Check("the old version put back, the added file gone", read.state == "restored" && place.Installed() == kOld);
    }
    // Ended at every change; then what the next start does, itself ended at every change; then
    // the start after that.
    auto everywhere = [&](const std::string& what, bool installedFirst, const std::function<void(Place&, const Step&)>& act,
                          const std::function<bool(const Place&, const State&)>& right) {
        int ends = 0, wrong = 0, missing = 0;
        for (int first = 0;; ++first) {
            bool reached = false;
            for (int second = 0;; ++second) {
                Place place(at);
                if (installedFirst) Install(place.folder, place.state);
                reached = EndedBefore(first, [&](const Step& step) { act(place, step); });
                if (!reached) break;
                ++ends;
                const std::string now = ReadAll(place.program);
                if (now != "old program" && now != "new program") ++missing;  // what the person would start
                const bool again = EndedBefore(second, [&](const Step& step) {
                    State state;
                    if (ReadState(place.folder, state)) Recover(place.folder, state, step);
                });
                const std::string then = ReadAll(place.program);
                if (then != "old program" && then != "new program") ++missing;
                State state;
                if (!ReadState(place.folder, state)) {
                    ++wrong;
                } else {
                    Recover(place.folder, state);
                    if (!right(place, state)) {
                        ++wrong;
                        std::printf("    ended before change %d, then %d: %s\n", first, second, state.state.c_str());
                    }
                }
                if (!again) break;
            }
            if (!reached) break;
        }
        Check(what + ", ended at every change: the program is always there", missing == 0 && ends > 20, std::to_string(missing) + " of " + std::to_string(ends));
        Check(what + ", ended at every change: one version, whole (" + std::to_string(ends) + " ways)", wrong == 0, std::to_string(wrong) + " wrong");
    };
    auto whole = [](const Place& place, const State& state) {
        if (state.state == "installed") return place.Installed() == New();
        return (state.state == "ready" || state.state == "failed") && place.Installed() == kOld;
    };
    everywhere("installing", false, [](Place& place, const Step& step) { Install(place.folder, place.state, step); }, whole);
    everywhere("putting back", true, [](Place& place, const Step& step) { Restore(place.folder, place.state, step); },
               [&](const Place& place, const State& state) {
                   return state.state == "installed" ? place.Installed() == New() : state.state == "restored" && place.Installed() == kOld;
               });

    int wrong = 0, errors = 0;
    for (int at_ = 0;; ++at_) {  // an error (a full disk...) at every change instead
        Place place(at);
        int count = 0;
        bool thrown = false;
        const bool ok = Install(place.folder, place.state, [&] {
            if (count++ == at_) {
                thrown = true;
                throw std::runtime_error("no more space");
            }
        });
        if (!thrown) break;
        ++errors;
        if (place.Installed() != (ok ? New() : kOld) || (!ok && place.state.why != "no more space")) ++wrong;
    }
    Check("an error at any change: one version, whole", wrong == 0 && errors > 8, std::to_string(wrong) + " of " + std::to_string(errors));

    auto refused = [&](const std::string& name, const std::vector<std::string>& files, const std::string& want, const std::function<void(Place&)>& change = {}) {
        Place place(at);
        if (change) change(place);
        std::string got = "it was taken";
        try {
            Plan(place.folder, place.program, files, "1.0", "1.1");
        } catch (const std::exception& e) {
            got = e.what();
        }
        Check(name, got.find(want) != std::string::npos, got);
        fs::permissions(place.root / "lib", fs::perms::owner_all);
    };
    refused("a release without the program is refused", {"bin/other", "lib/mixer/ext.so"}, "no program named");
    refused("a release laid out in another way is refused", {"programs/mixer"}, "installed in another way");
    refused("a file where a folder is, is refused", {"bin/mixer", "lib/mixer"}, "a folder where");
#ifndef _WIN32
    if (geteuid() != 0) {
        refused("a folder that isn't writable is refused", {"bin/mixer", "lib/new"}, "can't write", [](Place& place) {
            fs::permissions(place.root / "lib", fs::perms::owner_read | fs::perms::owner_exec);
        });
    }
#endif

    Place place(at);
    FolderLock one, two;
    Check("the update folder is one process's alone", one.Take(place.folder) && !two.Take(place.folder));
    one.Release();
    Check("and free again after it", two.Take(place.folder));
    Check("no lock on what isn't there", !one.Take(at / "nothing"));
    two.Release();
#ifndef _WIN32  // (a link takes special rights there)
    fs::create_directory_symlink(place.folder, at / "link");
    Check("nor through a link", !one.Take(at / "link"));
#endif
}

// A macOS app: the whole of Mixer.app changes places with the new one. (The code is the same on
// Linux, which has that call too.)
#ifndef _WIN32
void Bundle(const fs::path& scratch) {
    const Files_ before = {{"Contents/MacOS/mixer", "old program"}, {"Contents/Info.plist", "old"}, {"Contents/Resources/gone", "x"}};
    const Files_ after = {{"Contents/MacOS/mixer", "new program"}, {"Contents/Info.plist", "new"}, {"Contents/Resources/added", "y"}};
    const fs::path at = scratch / "Applications", app = at / "My Mixer.app";  // the person gave it another name
    const fs::path program = app / "Contents" / "MacOS" / "mixer", folder = UpdateFolder(program);
    Check("a .app is one thing, its update beside it", folder == at / ".My Mixer.app.update");
    std::vector<std::string> names;
    for (const auto& [name, data] : after) names.push_back("Mixer.app/" + name);
    auto lay = [&] {
        fs::remove_all(at);
        for (const auto& [name, data] : before) WriteAll(app / name, data);
        for (const auto& [name, data] : after) WriteAll(folder / "new" / "Mixer.app" / name, data);
        return Plan(folder, program, names, "1.0", "1.1");
    };
    State state = lay();
    Check("a .app installed", Install(folder, state) && state.state == "installed" && Tree(app) == after);
    Restore(folder, state);
    Check("and the old one put back", state.state == "restored" && Tree(app) == before);
    int ends = 0, wrong = 0;
    for (const bool back : {false, true}) {
        for (int first = 0;; ++first) {
            bool reached = false;
            for (int second = 0;; ++second) {
                state = lay();
                if (back) Install(folder, state);
                reached = EndedBefore(first, [&](const Step& step) { back ? Restore(folder, state, step) : void(Install(folder, state, step)); });
                if (!reached) break;
                ++ends;
                const bool again = EndedBefore(second, [&](const Step& step) {
                    if (ReadState(folder, state)) Recover(folder, state, step);
                });
                if (!ReadState(folder, state)) {
                    ++wrong;
                } else {
                    Recover(folder, state);
                    if (Tree(app) != (state.state == "installed" ? after : before)) ++wrong;
                }
                if (!again) break;
            }
            if (!reached) break;
        }
    }
    Check("a .app, ended at every change: one version, whole (" + std::to_string(ends) + " ways)", wrong == 0 && ends > 6, std::to_string(wrong) + " wrong");
    auto refused = [&](const std::string& name, const std::vector<std::string>& files, const std::string& want) {
        lay();
        std::string got = "it was taken";
        try {
            Plan(folder, program, files, "1.0", "1.1");
        } catch (const std::exception& e) {
            got = e.what();
        }
        Check(name, got.find(want) != std::string::npos, got);
    };
    refused("a release that isn't a .app is refused for one", {"bin/mixer"}, "installed in another way");
    refused("more than the .app is refused", {"Mixer.app/Contents/MacOS/mixer", "README"}, "more than the .app");
}
#else
// A program that runs can't be overwritten there, only moved; unless its file has a second name
// (KeepCopy's hard link, as installing makes one first): then Windows lets the name go. Both ways.
void Running(const fs::path& scratch) {
    const fs::path at = scratch / "running", program = at / "mixer.exe", fresh = at / "new.exe", trash = at / "trash";
    fs::create_directories(at);
    wchar_t self[32768];
    GetModuleFileNameW(nullptr, self, 32768);
    fs::copy_file(self, program);
    std::vector<PROCESS_INFORMATION> started;
    auto start = [&] {
        std::wstring command = L"mixer --sleep";
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            Check("the running program starts", false, std::to_string(GetLastError()));
            return false;
        }
        started.push_back(process);
        return true;
    };
    auto replaced = [&](const std::string& how, const std::string& id) {
        Check("a running program is replaced (" + how + ")", ReadAll(program) == "new program" && !fs::exists(fresh) && FileId(program) != id);
        Check("...and runs on", WaitForSingleObject(started.back().hProcess, 0) == WAIT_TIMEOUT);
    };

    // The old one kept as a copy, as on a disk without second names: the running file is moved aside.
    if (start()) {
        const std::string id = FileId(program);
        fs::copy_file(program, at / "old.exe");
        WriteAll(fresh, "new program");
        Replace(fresh, program, trash);
        replaced("its old one a copy", id);
        std::error_code error;
        Check("...its file moved aside", fs::exists(trash, error) && !fs::is_empty(trash, error));
        Replace(at / "old.exe", program, trash);
        Check("...and can be put back", ReadAll(program) == ReadAll(self));
    }
    // As installing does it: a second name kept first.
    if (start()) {
        const std::string id = FileId(program);
        KeepCopy(program, at / "old.exe");
        WriteAll(fresh, "new program");
        Replace(fresh, program, trash);
        replaced("its old one a second name", id);
        Replace(at / "old.exe", program, trash);
        Check("...and can be put back", ReadAll(program) == ReadAll(self) && FileId(program) == id);
    }
    for (PROCESS_INFORMATION& process : started) {  // the ones started above
        TerminateProcess(process.hProcess, 0);
        WaitForSingleObject(process.hProcess, 10000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    if (argc == 2 && std::string(argv[1]) == "--sleep") {  // the program that runs, in Running
        Sleep(60000);
        return 0;
    }
#endif
    if (argc != 2) {
        std::fprintf(stderr, "usage: uniapi_updater_files_test <tests/updater/files>\n");
        return 2;
    }
    const fs::path scratch = fs::temp_directory_path() / ("uniapi_updater_" + std::to_string(std::random_device()()));
    if (!fs::create_directory(scratch)) return 2;
    try {
        Texts();
        Files(argv[1], scratch);
        Swap(scratch);
#ifdef _WIN32
        Running(scratch);
#else
        Bundle(scratch);
#endif
    } catch (const std::exception& e) {
        Check("the test runs through", false, e.what());
    }
    std::error_code error;
    fs::remove_all(scratch, error);
    std::printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
