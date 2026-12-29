// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater test: a real app updates itself from a server on this machine. This program is
// both: started by itself it is the test, which installs copies of itself as "mixer" (its version
// written at the file's end), makes their releases with uniapi-release and serves them; a copy is
// the app. Everything an app does is a line in a file the test reads. Exits with 0 when every
// check passes.
//
//   uniapi_updater_test <uniapi-release> <the extension's folder>

#include "feed.hpp"

#include <uniapi/uniapi.h>
#include <uniapi/updater.hpp>

#include "c/c_internal.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

UNIAPI_ASSETS(updater_web);

extern "C" void run_capp(uniapi_app* app, const char* version, const char* url, const char* key, void (*log)(const char*));

namespace fs = std::filesystem;
namespace up = uniapi::updater;
using namespace std::chrono_literals;

namespace {

constexpr char kApp[] = "org.example.mixer";
constexpr std::string_view kMark = "\nuniapi updater test version ";

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
void WriteAll(const fs::path& path, const std::string& data) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
}

// --- The app -------------------------------------------------------------------------------------

std::string logFile, version;
void Log(const std::string& line) { std::ofstream(logFile, std::ios::app) << version << " " << line << "\n"; }

// mixer <what> <log file> <public key> <release file's address>...
int App(const std::string& ownVersion) {
    const std::vector<std::string> arguments = uniapi::arguments();
    const std::string what = arguments.at(0), key = arguments.at(2);
    std::vector<std::string> urls(arguments.begin() + 3, arguments.end());
    logFile = arguments.at(1);
    version = ownVersion.substr(0, ownVersion.find(' '));
    const bool broken = ownVersion != version;  // "1.1.0 broken": ends before its page is there
    Log("start " + what);

    uniapi::AppOptions options;
    options.title = "uniapi updater test";
    options.width = 400;
    options.height = 200;
    options.activate = false;
    options.dataDirectory = (fs::path(logFile).parent_path() / "profile").string();  // nothing in the home folder
    options.singleInstance = what == "update" ? "org.uniapi.updatertest" + fs::path(logFile).parent_path().filename().string() : "";
    if (what == "c") {
        uniapi_app app(options);
        app.app.serve(updater_web);
        app.app.navigate("/index.html");
        run_capp(&app, version.c_str(), urls[0].c_str(), key.c_str(), [](const char* line) { Log(line); });
        return 0;
    }
    bool seen300 = false;  // the page was there 300 ms ago
    uniapi::App app(options);
    if (what == "unconnected") {
        const fs::path pages = fs::path(logFile).parent_path() / "pages";
        WriteAll(pages / "index.html", "<!doctype html><title>updater</title>");
        app.serveDirectory(pages.string());
    } else {
        app.serve(updater_web);
    }
    app.navigate("/index.html");
    // Once the page is there and the updater had the time to see it: that makes a version good.
    bool ending = false;
    auto end = [&] {
        Log("end");
        if (std::exchange(ending, true)) return;
        app.every(300ms, [&] {
            if (std::exchange(seen300, app.connected() || what == "unconnected")) app.quit();
        });
    };
    app.every(25s, [&, first = true]() mutable {
        if (!first) Log("still here after 25 s"), app.quit();
        first = false;
    });

    std::unique_ptr<up::Updater> updater;
    size_t next = 0;
    uint64_t seen = 0;
    bool whole = false, cancelled = false;
    std::function<void()> begin = [&] {  // the next address; the end after the last
        if (next == urls.size()) return end();
        seen = 0, whole = false;
        updater = std::make_unique<up::Updater>(app, up::Options{kApp, version, urls[next++], {key}});
        if (what == "unconnected") updater->cameUp();
        updater->onAvailable = [&](const up::Release& r) {
            Log("available " + r.version + (r.failedBefore ? " failed before" : "") + (r.notes.empty() ? "" : " notes " + r.notes));
            if (what == "look") return end();
            try {
                updater->download();
            } catch (const std::exception& e) {
                Log(std::string("no download: ") + e.what() + (updater->canInstall() ? "" : " (can't install)"));
                end();
            }
        };
        updater->onUpToDate = [&] {
            Log("up to date");
            app.post(begin);
        };
        updater->onProgress = [&](uint64_t done, uint64_t total) {
            if (done < seen) Log("progress went back");
            seen = done;
            whole = done == total;
            if (what == "cancel" && !cancelled) {
                cancelled = true;
                updater->cancel();
                Log("cancelled");
                app.post([&] {
                    Log(std::string("then ") + (updater->available() && !updater->ready() ? "still available" : "gone"));
                    updater->download();
                });
            }
        };
        updater->onError = [&](const std::string& why) {
            Log("error " + why);
            app.post(begin);
        };
        updater->onReady = [&] {
            Log(whole ? "ready" : "ready without its progress");
            if (what == "exit") {
                updater->installOnExit();
                app.quit();
            } else if (what == "leave") {
                app.quit();
            } else {
                updater->restart();
            }
        };
        if (broken) return;
        updater->check();
    };
    begin();
    if (broken) return 1;
    app.run();
    Log("over");
    return 0;
}

// --- The test ------------------------------------------------------------------------------------

int passed = 0, failed = 0;
void Check(const std::string& name, bool ok, const std::string& detail = {}) {
    ok ? ++passed : ++failed;
    std::printf("%s%s%s\n", ok ? "  pass  " : "  FAIL  ", name.c_str(), (ok || detail.empty() ? "" : ":\n" + detail).c_str());
    std::fflush(stdout);
}

struct Answer {
    std::string status = "200 OK", headers, body;
    size_t cut = std::string::npos;        // so much of the body is sent, then the connection closed
    std::chrono::milliseconds pause{0};    // between pieces of 64 KB
};

class Server {
public:
    Server() {
        listen_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof address;
        if (bind(listen_, reinterpret_cast<sockaddr*>(&address), size) != 0 || listen(listen_, 64) != 0 ||
            getsockname(listen_, reinterpret_cast<sockaddr*>(&address), &size) != 0) {
            std::perror("the test's server");
            std::exit(2);
        }
        base = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
        std::thread([this] {
            for (;;) {
                const int client = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
                if (client >= 0) std::thread([this, client] { Serve(client); }).detach();
            }
        }).detach();
    }
    void Put(const std::string& path, Answer answer) {
        std::lock_guard<std::mutex> lock(mutex_);
        answers_[path] = std::move(answer);
    }
    std::string base;  // http://127.0.0.1:<port>/
    std::string requests() {
        std::lock_guard<std::mutex> lock(mutex_);
        return requests_;
    }

private:
    void Serve(int client) {
        std::string request;
        char buffer[4096];
        while (request.find("\r\n\r\n") == std::string::npos) {
            const ssize_t n = recv(client, buffer, sizeof buffer, 0);
            if (n <= 0) break;
            request.append(buffer, size_t(n));
        }
        const size_t start = request.find('/'), stop = request.find(' ', start);
        const std::string path = start == std::string::npos ? "" : request.substr(start + 1, stop - start - 1);
        Answer answer;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            requests_ += request;
            const auto it = answers_.find(path);
            answer = it == answers_.end() ? Answer{"404 Not Found", "", "nothing here"} : it->second;
        }
        const std::string head = "HTTP/1.1 " + answer.status + "\r\n" + answer.headers + "Content-Length: " + std::to_string(answer.body.size()) + "\r\nConnection: close\r\n\r\n";
        send(client, head.data(), head.size(), MSG_NOSIGNAL);
        const std::string body = answer.body.substr(0, answer.cut);
        for (size_t at = 0; at < body.size();) {
            const ssize_t n = send(client, body.data() + at, std::min<size_t>(body.size() - at, 65536), MSG_NOSIGNAL);
            if (n <= 0) break;
            at += size_t(n);
            std::this_thread::sleep_for(answer.pause);
        }
        close(client);
    }
    int listen_;
    std::mutex mutex_;
    std::map<std::string, Answer> answers_;
    std::string requests_;
};

int Run(const std::vector<std::string>& command) {
    std::vector<char*> argv;
    for (const std::string& text : command) argv.push_back(const_cast<char*>(text.c_str()));
    argv.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        execv(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

struct Test {
    fs::path scratch;
    std::string tool, self;
    fs::path extension;
    Server server;
    std::string key;
    up::Seed seed{};

    // The app installed as cmake --install does it.
    void Lay(const fs::path& root, const std::string& versionText) {
        WriteAll(root / "bin" / "mixer", self + std::string(kMark) + versionText + "\n");
        fs::permissions(root / "bin" / "mixer", fs::perms(0755));
        fs::create_directories(root / "lib" / "mixer" / "uniapi-webext");
        fs::copy_file(extension / "libuniapi_webext.so", root / "lib" / "mixer" / "uniapi-webext" / "libuniapi_webext.so", fs::copy_options::overwrite_existing);
        WriteAll(root / "lib" / "mixer" / "version", versionText.substr(0, versionText.find(' ')));
        WriteAll(root / "share" / "applications" / "mixer.desktop", "Exec=" + (root / "bin" / "mixer").string());
    }
    // A release of it made with uniapi-release, served as <name>/update.json and <name>/mixer-....zip.
    up::Feed Release(const std::string& name, const std::string& versionText, const std::string& notes = {}) {
        const fs::path from = scratch / "dist" / name, out = scratch / "web" / name;
        Lay(from, versionText);
        if (!notes.empty()) WriteAll(scratch / "notes.txt", notes);
        WriteAll(from / "lib" / "mixer" / ("added-in-" + versionText.substr(0, versionText.find(' '))), "x");
        std::vector<std::string> command = {tool, "make", "--id", kApp, "--version", versionText.substr(0, versionText.find(' ')), "--url", server.base + name,
                                            "--key", (scratch / "mixer.key").string(), "--out", out.string(), up::Platform() + "=" + from.string()};
        if (!notes.empty()) command.insert(command.end(), {"--notes", (scratch / "notes.txt").string()});
        if (Run(command) != 0) Check("uniapi-release makes " + name, false);
        for (const auto& entry : fs::directory_iterator(out)) server.Put(name + "/" + entry.path().filename().string(), {"200 OK", "", ReadAll(entry.path())});
        up::PublicKey publicKey;
        up::ParsePublicKey(key, publicKey);
        return up::ReadFeed(ReadAll(out / "update.json"), {publicKey}, kApp);
    }
    std::string Url(const std::string& name) { return server.base + name + "/update.json"; }

    struct Mixer {
        fs::path root, log;
        std::vector<std::string> command;
        pid_t child = 0;

        std::string Text() const { return ReadAll(log); }
        std::string Version() const { return ReadAll(root / "lib" / "mixer" / "version"); }
        bool Tidy() const { return !fs::exists(root / "bin" / ".mixer.update"); }
        void Start() {
            child = fork();
            if (child == 0) {
                std::vector<char*> argv;
                for (std::string& text : command) argv.push_back(text.data());
                argv.push_back(nullptr);
                // The installed app's own extension, not the build's.
                unsetenv("UNIAPI_WEBEXT_DIR");
                execv(argv[0], argv.data());
                _exit(127);
            }
        }
        // The process started here is over (what it started itself may not be).
        void Wait() {
            int status = 0;
            waitpid(child, &status, 0);
        }
        // Until `line` is there so many times.
        bool Until(const std::string& line, int times = 1) const {
            const auto start = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - start < 30s) {
                const std::string text = "\n" + Text();
                int count = 0;
                for (size_t at = 0; (at = text.find("\n" + line + "\n", at)) != std::string::npos; ++at) ++count;
                if (count >= times) return true;
                std::this_thread::sleep_for(20ms);
            }
            return false;
        }
    };
    Mixer Install(const std::string& name, const std::string& what, const std::vector<std::string>& urls, const std::string& versionText = "1.0.0") {
        Mixer mixer;
        mixer.root = scratch / "installed" / name;
        mixer.log = scratch / "logs" / name / "log";
        Lay(mixer.root, versionText);
        WriteAll(mixer.log, "");
        mixer.command = {(mixer.root / "bin" / "mixer").string(), what, mixer.log.string(), key};
        mixer.command.insert(mixer.command.end(), urls.begin(), urls.end());
        return mixer;
    }
    std::string Signed(up::Feed feed) { return up::WriteFeed(feed, seed); }

    void All();
};

void Test::All() {
    fs::create_directories(scratch);
    const std::string keyFile = (scratch / "mixer.key").string();
    Check("uniapi-release makes a key", Run({"/bin/sh", "-c", "'" + tool + "' key '" + keyFile + "' > '" + keyFile + ".pub' 2>/dev/null"}) == 0);
    key = ReadAll(keyFile + ".pub");
    key = key.substr(0, key.find('\n'));
    Check("the private key's file is its owner's alone", (fs::status(keyFile).permissions() & fs::perms(0777)) == fs::perms(0600));
    Check("and is never written over", Run({"/bin/sh", "-c", "'" + tool + "' key '" + keyFile + "' > /dev/null 2>&1"}) == 1);
    std::vector<uint8_t> secret;
    const std::string keyText = ReadAll(keyFile);
    const size_t space = keyText.find(' ');
    up::FromBase64(std::string_view(keyText).substr(space + 1, keyText.find('\n') - space - 1), secret);
    std::copy(secret.begin(), secret.end(), seed.begin());

    const up::Feed good = Release("good", "1.1.0", "Faster");
    Release("broken", "1.1.0 broken");
    const std::string platform = up::Platform();
    const std::string zip = ReadAll(scratch / "web" / "good" / ("mixer-1.1.0-" + platform + ".zip"));
    Check("the desktop entry isn't in the release", zip.find("mixer.desktop") == std::string::npos && zip.find("bin/mixer") != std::string::npos);

    // The zip behind two redirects, one of them relative, as GitHub's downloads are.
    server.Put("redirected/update.json", {"302 Found", "Location: " + server.base + "redirected/there.json\r\n", ""});
    up::Feed moved = good;
    moved.files[platform].url = server.base + "redirected/zip";
    server.Put("redirected/there.json", {"200 OK", "", Signed(moved)});
    server.Put("redirected/zip", {"302 Found", "Location: ../good/mixer-1.1.0-" + platform + ".zip\r\n", ""});

    // Releases that must be refused; each its own address, all tried by one app.
    std::vector<std::pair<std::string, std::string>> refused;  // address, a part of the error
    auto refuse = [&](const std::string& name, const std::string& body, const std::string& want) {
        server.Put(name + "/update.json", {"200 OK", "", body});
        refused.push_back({Url(name), want});
    };
    auto change = [&](const std::function<void(up::Feed&, up::Archive&)>& fn) {
        up::Feed feed = good;
        fn(feed, feed.files[platform]);
        return Signed(feed);
    };
    up::Seed stranger;
    stranger.fill(7);
    refuse("stranger", up::WriteFeed(good, stranger), "signature is wrong");
    refuse("other-app", change([](auto& feed, auto&) { feed.app = "org.example.player"; }), "another app");
    refuse("older", change([](auto& feed, auto&) { feed.version = "0.9.9"; }), "up to date");
    refuse("same", change([](auto& feed, auto&) { feed.version = "1.0"; }), "up to date");
    refuse("no-system", change([](auto& feed, auto&) { feed.files = {{"other-system", feed.files.begin()->second}}; }), "isn't there for");
    refuse("insecure", change([](auto&, auto& file) { file.url = "http://example.invalid/m.zip"; }), "isn't a secure one");
    refuse("no-zip", change([&](auto&, auto& file) { file.url = server.base + "nothing"; }), "404");
    refuse("hash", change([](auto&, auto& file) { file.sha512[5] = file.sha512[5] == 'a' ? 'b' : 'a'; }), "isn't the file the release names");
    refuse("smaller", change([](auto&, auto& file) { file.size -= 1; }), "bigger than the release says");
    refuse("bigger", change([](auto&, auto& file) { file.size += 1; }), "cut off");
    server.Put("cut.zip", {"200 OK", "", zip, zip.size() / 2});
    refuse("cut", change([&](auto&, auto& file) { file.url = server.base + "cut.zip"; }), "the update failed");
    server.Put("away.zip", {"302 Found", "Location: http://example.invalid/m.zip\r\n", ""});
    refuse("away", change([&](auto&, auto& file) { file.url = server.base + "away.zip"; }), "not a secure address");
    server.Put("round.zip", {"302 Found", "Location: round.zip\r\n", ""});
    refuse("round", change([&](auto&, auto& file) { file.url = server.base + "round.zip"; }), "without an end");
    refuse("big", std::string((1 << 20) + 10, 'x'), "too big");
    const fs::path files = UNIAPI_UPDATER_FILES;
    for (const auto& [name, want] : {std::pair{"up", "leads elsewhere"}, std::pair{"link", "a link"}, std::pair{"no-zip", "no zip"}}) {
        const std::string data = ReadAll(files / (std::string(name) + ".zip"));
        up::Sha512 hash;
        hash.Add(data.data(), data.size());
        const std::string address = std::string("bad-") + name;
        server.Put(address + ".zip", {"200 OK", "", data});
        refuse(address, change([&, hex = hash.Hex()](auto&, auto& file) { file = {server.base + address + ".zip", data.size(), hex}; }), want);
    }
    refused.push_back({Url("nowhere"), "404"});
    refused.push_back({"http://127.0.0.1:1/update.json", "looking for a new version failed"});
    std::vector<std::string> addresses;
    for (const auto& [address, want] : refused) addresses.push_back(address);

    Answer slow{"200 OK", "", zip};
    slow.pause = 30ms;
    server.Put("slow.zip", slow);
    server.Put("slow/update.json", {"200 OK", "", change([&](auto&, auto& file) { file.url = server.base + "slow.zip"; })});

    // The apps, a few at a time.
    Mixer update = Install("update", "update", {Url("redirected")});
    Mixer c = Install("c", "c", {Url("good")});
    Mixer bad = Install("refused", "update", addresses);
    Mixer broken = Install("broken", "update", {Url("broken")});
    WriteAll(update.root / "lib" / "mixer" / "theirs", "the person's");
    WriteAll(update.root / "lib" / "mixer" / "uniapi-webext" / "libuniapi_webext.so", "not the one");  // the release's replaces it
    for (Mixer* mixer : {&update, &c, &bad, &broken}) mixer->Start();
    for (Mixer* mixer : {&update, &c, &bad, &broken}) mixer->Wait();

    Check("updated: 1.0.0 to 1.1.0, which came up and says it is up to date", update.Until("1.1.0 over") &&
          update.Text().find("1.0.0 available 1.1.0 notes Faster\n1.0.0 ready\n") != std::string::npos &&
          update.Text().find("1.1.0 start update\n") != std::string::npos && update.Text().find("1.1.0 up to date\n1.1.0 end\n") != std::string::npos, update.Text());
    Check("every file is the new version's, others are left alone", update.Version() == "1.1.0" && fs::exists(update.root / "lib/mixer/added-in-1.1.0") &&
          ReadAll(update.root / "lib/mixer/theirs") == "the person's" &&
          ReadAll(update.root / "lib/mixer/uniapi-webext/libuniapi_webext.so") == ReadAll(extension / "libuniapi_webext.so"));
    Check("the desktop entry stayed", ReadAll(update.root / "share/applications/mixer.desktop") == "Exec=" + (update.root / "bin/mixer").string());
    Check("the old version is gone", update.Tidy());

    Check("updated over the C API", c.Until("1.1.0 end") && c.Version() == "1.1.0" &&
          c.Text() == "1.0.0 start c\n1.0.0 available 1.1.0 notes=Faster size=1 failed=0\n1.0.0 ready\n1.1.0 start c\n1.1.0 up to date\n1.1.0 end\n", c.Text());

    {
        std::vector<std::string> said;  // one line an address
        const std::string text = bad.Text();
        for (size_t at = 0; at < text.size();) {
            const size_t stop = text.find('\n', at);
            const std::string line = text.substr(at, stop - at);
            if (line.rfind("1.0.0 error ", 0) == 0 || line == "1.0.0 up to date") said.push_back(line);
            at = stop + 1;
        }
        Check("an answer for every bad release", said.size() == refused.size(), text);
        for (size_t i = 0; i < std::min(said.size(), refused.size()); ++i) {
            const std::string name = refused[i].first.substr(refused[i].first.find('/', 8) + 1);
            Check("refused: " + name.substr(0, name.find('/')) + " (" + refused[i].second + ")", said[i].find(refused[i].second) != std::string::npos, said[i]);
        }
        Check("nothing was installed or left behind", bad.Version() == "1.0.0" && bad.Tidy() && text.find("ready") == std::string::npos);
    }

    // 1.1.0 never comes up: started by the update, then by the person; the third start brings
    // 1.0.0 back, which starts and is told that 1.1.0 failed here.
    broken.command[1] = "look";
    Check("a broken version is installed", broken.Until("1.1.0 start update") && broken.Version() == "1.1.0", broken.Text());
    std::this_thread::sleep_for(300ms);  // that start ends by itself
    broken.Start();
    broken.Wait();
    Check("a second start tries it again", broken.Until("1.1.0 start look") && broken.Version() == "1.1.0", broken.Text());
    broken.Start();
    broken.Wait();
    Check("the third puts the old one back and starts it", broken.Until("1.0.0 over", 2) && broken.Until("1.0.0 start look") && broken.Version() == "1.0.0" &&
          !fs::exists(broken.root / "lib/mixer/added-in-1.1.0"), broken.Text());
    Check("which hears that this version failed before", broken.Text().find("1.0.0 available 1.1.0 failed before\n") != std::string::npos, broken.Text());

    Mixer exits = Install("exit", "exit", {Url("good")});
    Mixer leaves = Install("leave", "leave", {Url("good")});
    // Its page never connects (that a start is good, it says itself), three starts long.
    Mixer unconnected = Install("unconnected", "unconnected", {Url("good")});
    Mixer cancels = Install("cancel", "cancel", {Url("slow")});
    Mixer locked = Install("locked", "update", {Url("good")});
    // A package's: its folder isn't the person's to change.
    fs::permissions(locked.root / "bin", fs::perms(0555));
    for (Mixer* mixer : {&exits, &leaves, &cancels, &locked, &unconnected}) mixer->Start();
    for (Mixer* mixer : {&exits, &leaves, &cancels, &locked, &unconnected}) mixer->Wait();
    fs::permissions(locked.root / "bin", fs::perms(0755));

    Check("an app whose page never connects says itself that it works", unconnected.Until("1.1.0 over") && unconnected.Tidy(), unconnected.Text());
    Check("installOnExit installs", exits.Version() == "1.1.0" && exits.Text().find("1.0.0 ready\n1.0.0 over\n") != std::string::npos, exits.Text());
    std::this_thread::sleep_for(500ms);
    Check("without starting it", exits.Text().find("1.1.0") == exits.Text().rfind("1.1.0"), exits.Text());  // named once: available
    exits.Start();
    exits.Wait();
    Check("the next start is the new version, and tidies up", exits.Until("1.1.0 over") && exits.Tidy(), exits.Text());
    Check("closed without a word, nothing is installed or left", leaves.Text().find("1.0.0 ready\n") != std::string::npos && leaves.Version() == "1.0.0" && leaves.Tidy(), leaves.Text());
    Check("cancelled, it is still available, and downloads again", cancels.Until("1.1.0 over") && cancels.Version() == "1.1.0" &&
          cancels.Text().find("1.0.0 cancelled\n1.0.0 then still available\n1.0.0 ready\n") != std::string::npos, cancels.Text());
    if (geteuid() != 0) {
        Check("where it can't write it only tells", locked.Version() == "1.0.0" && locked.Text().find("1.0.0 available 1.1.0") != std::string::npos &&
              locked.Text().find("no download: this copy of the app can't be replaced by itself (can't install)") != std::string::npos, locked.Text());
    }
    Check("the server learns nothing about the person", server.requests().find("Cookie") == std::string::npos && server.requests().find("User-Agent") == std::string::npos &&
          server.requests().find("Accept-Language") == std::string::npos, server.requests().substr(0, 400));
}

}  // namespace

int main(int argc, char** argv) {
    const std::string self = ReadAll("/proc/self/exe");
    const size_t mark = self.rfind(kMark);
    if (mark != std::string::npos && self.size() - mark < 100) {  // (the constant itself lies further in)
        const size_t start = mark + kMark.size();
        return App(self.substr(start, self.size() - start - 1));
    }
    if (argc < 3) {
        std::fprintf(stderr, "usage: uniapi_updater_test <uniapi-release> <the extension's folder>\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    std::string scratch = (fs::temp_directory_path() / "uniapi_updater_XXXXXX").string();
    if (!mkdtemp(scratch.data())) return 2;
    {
        // Never destroyed: its server's thread runs until the process ends.
        Test& test = *new Test{scratch, argv[1], self, argv[2], {}, {}, {}};
        try {
            test.All();
        } catch (const std::exception& e) {
            Check("the test runs through", false, e.what());
        }
    }
    std::error_code error;
    if (!std::getenv("UNIAPI_TEST_KEEP")) fs::remove_all(scratch, error);
    std::printf("%d passed, %d failed\n", passed, failed);
    std::fflush(stdout);
    _exit(failed == 0 ? 0 : 1);
}
