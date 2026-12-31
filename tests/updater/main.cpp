// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater test: a real app updates itself from a server on this machine. This program is
// both: started by itself it is the test, which installs copies of itself as "mixer" (its version
// written at the file's end; macOS: in the .app, whose signature allows no such end), makes their
// releases with uniapi-release and serves them; a copy is the app. Everything an app does is a
// line in a file the test reads. Exits with 0 when every check passes.
//
//   uniapi_updater_test <uniapi-release> [<the extension's folder>]     (the folder: Linux)
//
// Installing is switched off on macOS until this test has passed there: it switches it on for its
// apps (UNIAPI_UPDATER_TRY; on Windows, where it is on since 2026-12-30, the setting does nothing).

#include "feed.hpp"
#include "install.hpp"

#include <uniapi/uniapi.h>
#include <uniapi/updater.hpp>

#include "c/c_internal.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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
#include <random>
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

// --- The system ----------------------------------------------------------------------------------

#ifdef _WIN32
using Socket = SOCKET;
using Process = HANDLE;
constexpr Process kNoProcess = nullptr;
constexpr int kNoSignal = 0;
void Close(Socket s) { closesocket(s); }
bool Valid(Socket s) { return s != INVALID_SOCKET; }

std::wstring Wide(const std::string& text) { return fs::u8path(text).native(); }
// Starts it; what it prints goes to `output`, if there is one. No argument here ends in a backslash
// or holds a quote.
Process Spawn(const std::vector<std::string>& command, const fs::path& output = {}) {
    std::wstring line;
    for (const std::string& text : command) line += (line.empty() ? L"\"" : L" \"") + Wide(text) + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!output.empty()) {
        SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
        file = CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited, CREATE_ALWAYS, 0, nullptr);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = file;
    }
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(Wide(command[0]).c_str(), line.data(), nullptr, nullptr, !output.empty(), 0, nullptr, nullptr, &startup, &process);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!started) return kNoProcess;
    CloseHandle(process.hThread);
    return process.hProcess;
}
int WaitFor(Process process) {
    if (process == kNoProcess) return -1;
    DWORD code = DWORD(-1);
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return int(code);
}
#else
using Socket = int;
using Process = pid_t;
constexpr Process kNoProcess = -1;
#ifdef MSG_NOSIGNAL
constexpr int kNoSignal = MSG_NOSIGNAL;
#else
constexpr int kNoSignal = 0;  // (SIGPIPE is ignored)
#endif
void Close(Socket s) { close(s); }
bool Valid(Socket s) { return s >= 0; }

Process Spawn(const std::vector<std::string>& command, const fs::path& output = {}) {
    std::vector<char*> argv;
    for (const std::string& text : command) argv.push_back(const_cast<char*>(text.c_str()));
    argv.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        if (!output.empty()) {
            const int file = open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            const int nothing = open("/dev/null", O_WRONLY);
            dup2(file, 1);
            dup2(nothing, 2);
        }
        execv(argv[0], argv.data());
        _exit(127);
    }
    return child;
}
int WaitFor(Process process) {
    int status = 0;
    if (process == kNoProcess || waitpid(process, &status, 0) != process) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif
int Run(const std::vector<std::string>& command, const fs::path& output = {}) { return WaitFor(Spawn(command, output)); }

// How an app lies on this system, from the folder it is installed in.
#ifdef _WIN32
const fs::path kProgram = "mixer.exe", kData = "data";
#elif defined(__APPLE__)
const fs::path kProgram = "Mixer.app/Contents/MacOS/mixer", kData = "Mixer.app/Contents/Resources";
#else
const fs::path kProgram = "bin/mixer", kData = "lib/mixer";
#endif

// --- The app -------------------------------------------------------------------------------------

std::string logFile, version;
void Log(const std::string& line) { std::ofstream(fs::u8path(logFile), std::ios::app | std::ios::binary) << version << " " << line << "\n"; }

// mixer <what> <log file> <public key> <release file's address>...
int App(const std::string& ownVersion) {
    const std::vector<std::string> arguments = uniapi::arguments();
    const std::string what = arguments.at(0), key = arguments.at(2);
    std::vector<std::string> urls(arguments.begin() + 3, arguments.end());
    logFile = arguments.at(1);
    version = ownVersion.substr(0, ownVersion.find(' '));
    const bool broken = ownVersion != version;  // "1.1.0 broken": ends before its page is there
    Log("start " + what);
#ifdef __APPLE__
    if (what == "opened") {  // the system names every start of its own anew
        const char* service = std::getenv("XPC_SERVICE_NAME");
        Log(std::string("service ") + (service ? service : ""));
    }
#endif

    uniapi::AppOptions options;
    options.title = "uniapi updater test";
    options.width = 400;
    options.height = 200;
    options.activate = false;
    options.dataDirectory = (fs::u8path(logFile).parent_path() / "profile").u8string();  // nothing in the home folder
    options.singleInstance = what == "update" ? "org.uniapi.updatertest" + fs::u8path(logFile).parent_path().filename().u8string() : "";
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
        const fs::path pages = fs::u8path(logFile).parent_path() / "pages";
        WriteAll(pages / "index.html", "<!doctype html><title>updater</title>");
        app.serveDirectory(pages.u8string());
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
        listen_ = socket(AF_INET, SOCK_STREAM, 0);
        Alone(listen_);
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
                const Socket client = accept(listen_, nullptr, nullptr);
                if (!Valid(client)) continue;
                Alone(client);
                std::thread([this, client] { Serve(client); }).detach();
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
    // Not for the apps started meanwhile: one that held it would keep the connection open.
    static void Alone(Socket s) {
#ifdef _WIN32
        SetHandleInformation(reinterpret_cast<HANDLE>(s), HANDLE_FLAG_INHERIT, 0);
#else
        fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
    }
    void Serve(Socket client) {
        std::string request;
        char buffer[4096];
        while (request.find("\r\n\r\n") == std::string::npos) {
            const auto n = recv(client, buffer, sizeof buffer, 0);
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
        send(client, head.data(), int(head.size()), kNoSignal);
        const std::string body = answer.body.substr(0, answer.cut);
        for (size_t at = 0; at < body.size();) {
            const auto n = send(client, body.data() + at, int(std::min<size_t>(body.size() - at, 65536)), kNoSignal);
            if (n <= 0) break;
            at += size_t(n);
            std::this_thread::sleep_for(answer.pause);
        }
        Close(client);
    }
    Socket listen_;
    std::mutex mutex_;
    std::map<std::string, Answer> answers_;
    std::string requests_;
};

struct Test {
    fs::path scratch;
    std::string tool, self;
    fs::path extension;
    Server server;
    std::string key;
    up::Seed seed{};

    // The app installed, as cmake --install does it.
    void Lay(const fs::path& root, const std::string& versionText) {
        const std::string number = versionText.substr(0, versionText.find(' '));
#ifdef __APPLE__
        WriteAll(root / kProgram, self);
        WriteAll(root / kData / "text", versionText);
        // A plain http address on this machine: the system wants to be told.
        WriteAll(root / "Mixer.app/Contents/Info.plist", R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>mixer</string>
<key>CFBundleIdentifier</key><string>org.example.mixer</string>
<key>CFBundleName</key><string>Mixer</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>)" + number + R"(</string>
<key>CFBundleVersion</key><string>)" + number + R"(</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSAppTransportSecurity</key><dict><key>NSAllowsLocalNetworking</key><true/></dict>
</dict></plist>
)");
#else
        WriteAll(root / kProgram, self + std::string(kMark) + versionText + "\n");
#endif
        fs::permissions(root / kProgram, fs::perms(0755));
        WriteAll(root / kData / "version", number);
#ifdef __linux__
        fs::create_directories(root / kData / "uniapi-webext");
        fs::copy_file(extension / "libuniapi_webext.so", root / kData / "uniapi-webext" / "libuniapi_webext.so", fs::copy_options::overwrite_existing);
        WriteAll(root / "share" / "applications" / "mixer.desktop", "Exec=" + (root / kProgram).string());
#endif
    }
    // The last thing done to an app: macOS signs the whole of it.
    void Sign(const fs::path& root) {
#ifdef __APPLE__
        if (Run({"/usr/bin/codesign", "--force", "--sign", "-", (root / "Mixer.app").string()}) != 0) Check("codesign signs " + root.string(), false);
#else
        (void)root;
#endif
    }
    // A release of it made with uniapi-release, served as <name>/update.json and <name>/mixer-....zip.
    up::Feed Release(const std::string& name, const std::string& versionText, const std::string& notes = {}) {
        const fs::path from = scratch / "dist" / name, out = scratch / "web" / name;
        Lay(from, versionText);
        if (!notes.empty()) WriteAll(scratch / "notes.txt", notes);
        WriteAll(from / kData / ("added-in-" + versionText.substr(0, versionText.find(' '))), "x");
        Sign(from);
#ifdef __APPLE__
        const fs::path app = from / "Mixer.app";
#else
        const fs::path app = from;
#endif
        std::vector<std::string> command = {tool, "make", "--id", kApp, "--version", versionText.substr(0, versionText.find(' ')), "--url", server.base + name,
                                            "--key", (scratch / "mixer.key").u8string(), "--out", out.u8string(), up::Platform() + "=" + app.u8string()};
        if (!notes.empty()) command.insert(command.end(), {"--notes", (scratch / "notes.txt").u8string()});
        if (Run(command) != 0) Check("uniapi-release makes " + name, false);
        for (const auto& entry : fs::directory_iterator(out)) server.Put(name + "/" + entry.path().filename().u8string(), {"200 OK", "", ReadAll(entry.path())});
        up::PublicKey publicKey;
        up::ParsePublicKey(key, publicKey);
        return up::ReadFeed(ReadAll(out / "update.json"), {publicKey}, kApp);
    }
    std::string Url(const std::string& name) { return server.base + name + "/update.json"; }

    struct Mixer {
        fs::path root, log;
        std::vector<std::string> command;
        Process child = kNoProcess;

        std::string Text() const { return ReadAll(log); }
        std::string Version() const { return ReadAll(root / kData / "version"); }
        bool Tidy() const { return !fs::exists(up::UpdateFolder(root / kProgram)); }
        void Start() { child = Spawn(command); }
#ifdef __APPLE__
        // As the Finder does it. (Wait() is then for `open`, not for the app.)
        void Open() {
            std::vector<std::string> opening = {"/usr/bin/open", "-n", "-g", (root / "Mixer.app").string(), "--args"};
            opening.insert(opening.end(), command.begin() + 1, command.end());
            child = Spawn(opening);
        }
        // What follows `start` in the first line that begins with it.
        std::string After(const std::string& start) const {
            const std::string text = "\n" + Text();
            const size_t at = text.find("\n" + start);
            return at == std::string::npos ? "" : text.substr(at + 1 + start.size(), text.find('\n', at + 1) - at - 1 - start.size());
        }
#endif
        // The process started here is over (what it started itself may not be).
        void Wait() { WaitFor(std::exchange(child, kNoProcess)); }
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
        Sign(mixer.root);
        WriteAll(mixer.log, "");
        mixer.command = {(mixer.root / kProgram).u8string(), what, mixer.log.u8string(), key};
        mixer.command.insert(mixer.command.end(), urls.begin(), urls.end());
        return mixer;
    }
    std::string Signed(up::Feed feed) { return up::WriteFeed(feed, seed); }

    void All();
};

void Test::All() {
    fs::create_directories(scratch);
    const std::string keyFile = (scratch / "mixer.key").u8string();
    Check("uniapi-release makes a key", Run({tool, "key", keyFile}, scratch / "mixer.pub") == 0);
    key = ReadAll(scratch / "mixer.pub");
    key = key.substr(0, key.find_first_of("\r\n"));
#ifndef _WIN32
    Check("the private key's file is its owner's alone", (fs::status(keyFile).permissions() & fs::perms(0777)) == fs::perms(0600));
#endif
    Check("and is never written over", Run({tool, "key", keyFile}, scratch / "again") == 1);
    std::vector<uint8_t> secret;
    const std::string keyText = ReadAll(scratch / "mixer.key");
    const size_t space = keyText.find(' ');
    up::FromBase64(std::string_view(keyText).substr(space + 1, keyText.find('\n') - space - 1), secret);
    std::copy(secret.begin(), secret.end(), seed.begin());

    const up::Feed good = Release("good", "1.1.0", "Faster");
    Release("broken", "1.1.0 broken");
    const std::string platform = up::Platform();
    const std::string zip = ReadAll(scratch / "web" / "good" / ("mixer-1.1.0-" + platform + ".zip"));
    Check("the release holds the program", zip.find(kProgram.generic_u8string()) != std::string::npos);
#ifdef __linux__
    Check("the desktop entry isn't in it", zip.find("mixer.desktop") == std::string::npos);
#endif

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
#ifndef __APPLE__  // (there the whole .app is replaced)
    WriteAll(update.root / kData / "theirs", "the person's");
#endif
#ifdef __linux__
    WriteAll(update.root / kData / "uniapi-webext" / "libuniapi_webext.so", "not the one");  // the release's replaces it
#endif
    for (Mixer* mixer : {&update, &c, &bad, &broken}) mixer->Start();
    for (Mixer* mixer : {&update, &c, &bad, &broken}) mixer->Wait();

    Check("updated: 1.0.0 to 1.1.0, which came up and says it is up to date", update.Until("1.1.0 over") &&
          update.Text().find("1.0.0 available 1.1.0 notes Faster\n1.0.0 ready\n") != std::string::npos &&
          update.Text().find("1.1.0 start update\n") != std::string::npos && update.Text().find("1.1.0 up to date\n1.1.0 end\n") != std::string::npos, update.Text());
    Check("every file is the new version's", update.Version() == "1.1.0" && fs::exists(update.root / kData / "added-in-1.1.0"));
#ifdef __APPLE__
    Check("its signature is whole", Run({"/usr/bin/codesign", "--verify", "--strict", (update.root / "Mixer.app").string()}) == 0);
#else
    Check("others are left alone", ReadAll(update.root / kData / "theirs") == "the person's");
#endif
#ifdef __linux__
    Check("the extension is the new one's, the desktop entry stayed",
          ReadAll(update.root / kData / "uniapi-webext/libuniapi_webext.so") == ReadAll(extension / "libuniapi_webext.so") &&
          ReadAll(update.root / "share/applications/mixer.desktop") == "Exec=" + (update.root / kProgram).string());
#endif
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

#ifdef __APPLE__
    {
        Mixer opened = Install("opened", "opened", {Url("good")});
        opened.Open();
        opened.Wait();
        const bool over = opened.Until("1.1.0 over");
        const std::string first = opened.After("1.0.0 service "), second = opened.After("1.1.0 service ");
        Check("an app the system started is started by the system again, with its arguments", over && opened.Version() == "1.1.0" && opened.Tidy() &&
              first.rfind("application.org.example.mixer.", 0) == 0 && second.rfind("application.org.example.mixer.", 0) == 0 && first != second, opened.Text());
    }
#endif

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
          !fs::exists(broken.root / kData / "added-in-1.1.0"), broken.Text());
    Check("which hears that this version failed before", broken.Text().find("1.0.0 available 1.1.0 failed before\n") != std::string::npos, broken.Text());

    Mixer exits = Install("exit", "exit", {Url("good")});
    Mixer leaves = Install("leave", "leave", {Url("good")});
    // Its page never connects (that a start is good, it says itself), three starts long.
    Mixer unconnected = Install("unconnected", "unconnected", {Url("good")});
    Mixer cancels = Install("cancel", "cancel", {Url("slow")});
    for (Mixer* mixer : {&exits, &leaves, &cancels, &unconnected}) mixer->Start();
#ifndef _WIN32
    // A package's: its folder isn't the person's to change.
    Mixer locked = Install("locked", "update", {Url("good")});
    const fs::path place = up::UpdateFolder(locked.root / kProgram).parent_path();
    fs::permissions(place, fs::perms(0555));
    locked.Start();
    locked.Wait();
    fs::permissions(place, fs::perms(0755));
#endif
    for (Mixer* mixer : {&exits, &leaves, &cancels, &unconnected}) mixer->Wait();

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
#ifndef _WIN32
    if (geteuid() != 0) {
        Check("where it can't write it only tells", locked.Version() == "1.0.0" && locked.Text().find("1.0.0 available 1.1.0") != std::string::npos &&
              locked.Text().find("no download: this copy of the app can't be replaced by itself (can't install)") != std::string::npos, locked.Text());
    }
#endif
    std::string asked = server.requests();
#ifdef __APPLE__  // it always sends these two; what they say is the same for everyone
    for (const std::string line : {"User-Agent: uniapi\r\n", "Accept-Language: *\r\n"}) {
        for (size_t at; (at = asked.find(line)) != std::string::npos;) asked.erase(at, line.size());
    }
#endif
    Check("the server learns nothing about the person", !asked.empty() && asked.find("Cookie") == std::string::npos &&
          asked.find("User-Agent") == std::string::npos && asked.find("Accept-Language") == std::string::npos, asked.substr(0, 400));
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path program = fs::u8path(uniapi::executablePath());
#ifdef __APPLE__
    const std::string text = ReadAll(program.parent_path().parent_path() / "Resources" / "text");
    if (!text.empty()) return App(text);
    const std::string self = ReadAll(program);
#else
    const std::string self = ReadAll(program);
    const size_t mark = self.rfind(kMark);
    if (mark != std::string::npos && self.size() - mark < 100) {  // (the constant itself lies further in)
        const size_t start = mark + kMark.size();
        return App(self.substr(start, self.size() - start - 1));
    }
#endif
#ifdef __linux__
    const int needed = 3;
#else
    const int needed = 2;
#endif
    if (argc < needed) {
        std::fprintf(stderr, "usage: uniapi_updater_test <uniapi-release> [<the extension's folder>]\n");
        return 2;
    }
#ifdef _WIN32
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
    SetEnvironmentVariableW(L"UNIAPI_UPDATER_TRY", L"1");
#else
    signal(SIGPIPE, SIG_IGN);
    setenv("UNIAPI_UPDATER_TRY", "1", 1);
    unsetenv("UNIAPI_WEBEXT_DIR");  // the installed app's own extension, not the build's
#endif
    const fs::path scratch = fs::temp_directory_path() / ("uniapi_updater_" + std::to_string(std::random_device()()));
    if (!fs::create_directory(scratch)) return 2;
    {
        // Never destroyed: its server's thread runs until the process ends.
        Test& test = *new Test{scratch, argv[1], self, argc > 2 ? argv[2] : "", {}, {}, {}};
        try {
            test.All();
        } catch (const std::exception& e) {
            Check("the test runs through", false, e.what());
        }
    }
    if (!std::getenv("UNIAPI_TEST_KEEP")) {
        // Windows: the web view's own processes hold the profiles a moment longer.
        for (int tries = 0; tries < 50 && fs::exists(scratch); ++tries) {
            std::error_code error;
            fs::remove_all(scratch, error);
            if (error) std::this_thread::sleep_for(200ms);
        }
    }
    std::printf("%d passed, %d failed\n", passed, failed);
    std::fflush(stdout);
    std::_Exit(failed == 0 ? 0 : 1);
}
