// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// uniapi::Remote (uniapi/remote.hpp): a web server for browsers on the network. A page in one is a
// Window of the App (core/attach.hpp) whose native window is its connection, a WebSocket:
//
//   GET  /<file>                       the app's files, with the cookie; without it the page that
//                                      asks for the code (html) or 403
//   GET  /?code=XXXXXXXX               the cookie, and on to /  (the link, the QR code)
//   POST /uniapi/remote/enter          the same from that page's form
//   GET  /uniapi/remote?page=/a.html   the WebSocket (web/remote.js says what goes over it)
//   .../uniapi/remote/<token>/uniapi/  that page's uploads, downloads and stream data, the token
//                                      known to it alone
//   GET  /uniapi/remote/here           whether there is an app, for a page that lost it
//
// The server's threads only carry: everything about the App happens on the UI thread, where they
// post it and wait for what they need. Since nothing waits for them there, a browser that is slow
// or asleep holds up nothing but its own threads: what goes to it queues in its Connection, which
// a thread of its own empties.

#include <uniapi/remote.hpp>

#include "core/attach.hpp"
#include "core/ending.hpp"
#include "core/placement.hpp"

// What a stop may wait for a browser to confirm it.
#define CPPHTTPLIB_WEBSOCKET_CLOSE_TIMEOUT_SECOND 1
#include <httplib.h>

#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

UNIAPI_ASSETS(remote_web);

namespace uniapi {

namespace {

using Clock = std::chrono::steady_clock;
using httplib::Server;

constexpr char kSigns[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";  // without those taken for another
constexpr size_t kCodeSigns = 8;
constexpr int kWrongCodes = 10;  // an address' in a minute
constexpr size_t kMostQueued = size_t(64) << 20;    // to a browser that doesn't take it: then it is dropped
constexpr size_t kMostUnread = size_t(16) << 20;    // from one, before it has to wait for the app
constexpr size_t kEach = 128;  // what a message takes besides its text, in both: many small ones count too
constexpr size_t kMostInMessage = size_t(64) << 20;  // one message's JSON
constexpr size_t kMostInUpload = size_t(1) << 30;    // one binary value
constexpr int kPingEvery = 10;  // s; two without an answer: gone

const std::string kBase = "/uniapi/remote";

// Runs fn; an exception escaping it is printed, as uniapi does for handlers.
template <typename F>
void Guarded(const char* what, F&& fn) {
    try {
        fn();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "uniapi: %s failed: %s\n", what, e.what());
    } catch (...) {
        std::fprintf(stderr, "uniapi: %s failed\n", what);
    }
}

// Each sign equally likely.
std::string RandomSigns(const char* signs, size_t kinds, size_t count) {
    std::random_device device;
    std::uniform_int_distribution<size_t> any(0, kinds - 1);
    std::string text;
    while (text.size() < count) text += signs[any(device)];
    return text;
}
std::string RandomCode() { return RandomSigns(kSigns, sizeof kSigns - 1, kCodeSigns); }
std::string RandomSecret() { return RandomSigns("0123456789abcdef", 16, 40); }  // 160 bits

// A code as somebody typed it: with a dash or spaces, in small letters.
std::string PlainCode(const std::string& typed) {
    std::string code;
    for (char c : typed) {
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) code += c;
    }
    return code;
}

// In a time that doesn't tell where they differ.
bool Same(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char different = 0;
    for (size_t i = 0; i < a.size(); ++i) different = static_cast<unsigned char>(different | (a[i] ^ b[i]));
    return different == 0;
}

// Whether an IPv4 address is of a network that isn't the internet.
bool IsPrivate(const std::string& address) {
    in_addr parsed{};
    if (inet_pton(AF_INET, address.c_str(), &parsed) != 1) return false;
    const uint32_t ip = ntohl(parsed.s_addr);
    const auto in = [&](uint32_t network, int bits) { return ip >> (32 - bits) == network >> (32 - bits); };
    return in(0x7F000000, 8) || in(0x0A000000, 8) || in(0xAC100000, 12) || in(0xC0A80000, 16) ||
           in(0xA9FE0000, 16) ||  // without a DHCP server
           in(0x64400000, 10);    // 100.64.0.0: VPNs such as Tailscale
}

// This computer's IPv4 addresses, the one it reaches others from first.
std::vector<std::string> Addresses() {
    std::vector<std::string> found;
    const auto add = [&](const sockaddr* address) {
        char text[INET_ADDRSTRLEN] = {};
        if (!address || address->sa_family != AF_INET) return;
        const auto* in = reinterpret_cast<const sockaddr_in*>(address);
        if (ntohl(in->sin_addr.s_addr) >> 24 == 127 || in->sin_addr.s_addr == 0) return;
        if (!inet_ntop(AF_INET, &in->sin_addr, text, sizeof text)) return;
        if (std::find(found.begin(), found.end(), text) == found.end()) found.push_back(text);
    };
    sockaddr_in there{}, here{};
    there.sin_family = AF_INET;
    there.sin_port = htons(9);
    inet_pton(AF_INET, "192.0.2.1", &there.sin_addr);  // nothing is sent: it asks which way it would go
    const socket_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s != INVALID_SOCKET) {
        socklen_t size = sizeof here;
        if (connect(s, reinterpret_cast<sockaddr*>(&there), sizeof there) == 0 &&
            getsockname(s, reinterpret_cast<sockaddr*>(&here), &size) == 0) {
            add(reinterpret_cast<sockaddr*>(&here));
        }
        httplib::detail::close_socket(s);
    }
#ifdef _WIN32
    char host[256] = {};
    addrinfo hints{}, *all = nullptr;
    hints.ai_family = AF_INET;
    if (gethostname(host, sizeof host - 1) == 0 && getaddrinfo(host, nullptr, &hints, &all) == 0) {
        for (const addrinfo* i = all; i; i = i->ai_next) add(i->ai_addr);
        freeaddrinfo(all);
    }
#else
    ifaddrs* all = nullptr;
    if (getifaddrs(&all) == 0) {
        for (const ifaddrs* i = all; i; i = i->ifa_next) {
            if (!(i->ifa_flags & IFF_RUNNING)) continue;
            const std::string name = i->ifa_name;  // those of containers and virtual machines lead nowhere
            const auto starts = [&](const char* with) { return name.rfind(with, 0) == 0; };
            if (starts("docker") || starts("br-") || starts("veth") || starts("virbr")) continue;
            add(i->ifa_addr);
        }
        freeifaddrs(all);
    }
#endif
    return found;
}

// What a browser mustn't keep.
void NoStore(httplib::Response& response) {
    response.headers.erase("Cache-Control");
    response.set_header("Cache-Control", "no-store");
}

std::string EscapeHtml(const std::string& text) {
    std::string escaped;
    for (char c : text) {
        switch (c) {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        case '"': escaped += "&quot;"; break;
        default: escaped += c;
        }
    }
    return escaped;
}

std::string WebFile(const char* path) {
    const Asset* file = remote_web.find(path);
    if (!file) return {};
    const AssetData data = assetData(*file);
    return std::string(reinterpret_cast<const char*>(data.data), data.size);
}

bool StartsWith(const std::string& text, const std::string& with) { return text.compare(0, with.size(), with) == 0; }

// What the server's threads need to know and the UI thread may change.
struct Secrets {
    std::mutex mutex;
    std::string code;
    std::string cookie;  // what a browser that was let in shows
};

// Ends the server's waits for the UI thread.
struct Gate {
    std::mutex mutex;
    std::condition_variable changed;
    bool stopped = false;  // set on the UI thread: from then on nothing posted to it runs
};

// A browser's page: what goes to it, and (on the UI thread) the App's window for it.
struct Connection {
    std::string address, agent, document, token;

    // The UI thread's.
    Window* window = nullptr;  // null: not yet, or no more
    detail::BackendEvents events;

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::string> queue;
    size_t queued = 0;     // bytes in it
    bool finished = false;  // nothing more is taken; what is queued still goes
    bool broken = false;    // nothing goes any more
    size_t unread = 0;     // bytes from the page the app hasn't seen yet

    void Push(std::string text) {
        std::lock_guard<std::mutex> lock(mutex);
        if (finished || broken) return;
        queued += text.size() + kEach;
        if (queued > kMostQueued) {  // it takes nothing any more: its page starts anew once it does
            broken = true;
            queue.clear();
        } else {
            queue.push_back(std::move(text));
        }
        changed.notify_all();
    }
    // `last` (if any) is the last thing it hears.
    void Finish(const std::string& last) {
        if (!last.empty()) Push(last);
        std::lock_guard<std::mutex> lock(mutex);
        finished = true;
        changed.notify_all();
    }
};

// A browser's page to the core: a window without a frame.
class RemoteWindow : public detail::BackendWindow {
public:
    RemoteWindow(std::shared_ptr<Connection> connection, std::function<void(Connection*)> close)
        : connection_(std::move(connection)), close_(std::move(close)) {}
    ~RemoteWindow() override {
        connection_->window = nullptr;
        connection_->Finish({});
    }
    void Navigate(const std::string& path) override {
        connection_->Push("g" + (path.empty() || path.front() != '/' ? "/" + path : path));
    }
    void PostToPage(const std::string& text) override { connection_->Push(text); }
    void Close() override {
        connection_->Finish("c");
        close_(connection_.get());
    }

    void ShareRegion(detail::SharedRegion&, const std::string&, bool) override {}
    void SetTitle(const std::string&) override {}
    void SetFullscreen(bool) override {}
    void SetSize(int, int) override {}
    bool IsFullscreen() const override { return false; }
    void SetTitleBar(TitleBar) override {}
    TitleBar GetTitleBar() const override { return TitleBar::System; }
    void Show() override {}
    void SetVisible(bool) override {}
    bool IsVisible() const override { return true; }
    bool SetIcon(const unsigned char*, size_t) override { return false; }
    void OpenDevTools() override {}
    Size CurrentSize() const override { return {}; }
    std::optional<Point> Position() const override { return std::nullopt; }
    bool SetPosition(int, int) override { return false; }
    void Center() override {}
    detail::WindowState State() const override { return detail::WindowState::Normal; }
    void SetState(detail::WindowState) override {}
    detail::Bounds NormalBounds() const override { return {}; }
    bool SetAlwaysOnTop(bool) override { return false; }
    bool IsAlwaysOnTop() const override { return false; }
    bool SetUnderlay(void*) override { return false; }
    std::vector<Screen> Screens() const override { return {}; }

private:
    std::shared_ptr<Connection> connection_;
    std::function<void(Connection*)> close_;
};

}  // namespace

struct Remote::Impl {
    // The server from a start() to its stop(). It may outlast that a little, for a browser that
    // doesn't answer; the App's end, or the Remote's, waits for it.
    class Session {
    public:
        Session(Impl& owner, int port);
        ~Session() { Join(); }
        void Stop(bool ending);  // on the UI thread: nothing of it reaches the App any more
        void Join() {
            if (thread_.joinable()) thread_.join();
        }
        bool Done() const { return done_; }
        std::vector<std::shared_ptr<Connection>> connections;  // the UI thread's
        void Gone(Connection* connection);                      // the UI thread's

    private:
        bool OnUi(std::function<void()> fn);
        Server::HandlerResponse Before(const httplib::Request& request, httplib::Response& response);
        bool LetIn(const httplib::Request& request) const;
        void Enter(const httplib::Request& request, httplib::Response& response, const std::string& typed);
        void AskForCode(httplib::Response& response, const std::string& say, int status) const;
        void Files(const httplib::Request& request, httplib::Response& response);
        void PageRequest(const httplib::Request& request, httplib::Response& response);
        void Page(const httplib::Request& request, httplib::ws::WebSocket& socket);
        void Attach(const std::shared_ptr<Connection>& connection);

        Impl& owner_;
        const RemoteOptions options_;
        const std::shared_ptr<Secrets> secrets_;
        const std::string cookieName_;
        Server http_;
        std::thread thread_;
        std::atomic<bool> done_{false};

        const std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();

        struct Wrong {
            int count = 0;
            Clock::time_point since;
        };
        std::mutex wrongMutex_;
        std::unordered_map<std::string, Wrong> wrong_;  // codes, by address
    };

    Remote* owner = nullptr;  // null: destroyed
    App* app = nullptr;       // null: ended
    RemoteOptions options;
    std::shared_ptr<Secrets> secrets = std::make_shared<Secrets>();
    std::unique_ptr<Session> session;
    std::vector<std::unique_ptr<Session>> stopped;  // that may still have a thread
    bool on = false;     // what is remembered
    bool wasOn = false;
    int endingStep = 0;
    bool changePosted = false;
    std::weak_ptr<Impl> self;

    void Load();
    void Save() const;
    void Changed();
    void Stop(bool ending);
    void End();
};

// ----------------------------------------------------------------------------------------
// The server

Remote::Impl::Session::Session(Impl& owner, int port)
    : owner_(owner), options_(owner.options), secrets_(owner.secrets),
      cookieName_("uniapi_" + std::to_string(port)) {  // (cookies aren't kept apart by port)
    const size_t pages = size_t(options_.maxBrowsers);
    // Each page has its WebSocket, and browsers up to six connections more.
    http_.new_task_queue = [pages] { return new httplib::ThreadPool(4, 16 + pages * 8); };
    http_.set_socket_options([](socket_t s) {
#ifdef _WIN32
        httplib::set_socket_opt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(s, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    });
    http_.set_tcp_nodelay(true);
    http_.set_payload_max_length(kMostInUpload);
    http_.set_websocket_max_message_length(kMostInMessage);
    http_.set_websocket_ping_interval(time_t(kPingEvery));
    http_.set_websocket_max_missed_pongs(2);
    http_.set_pre_routing_handler([this](const httplib::Request& request, httplib::Response& response) {
        return Before(request, response);
    });
    http_.Post(".*", [this](const httplib::Request& request, httplib::Response& response) {
        if (request.path == kBase + "/enter") {
            Enter(request, response, request.get_param_value("code"));
        } else {
            PageRequest(request, response);
        }
    });
    http_.WebSocket(kBase, [this](const httplib::Request& request, httplib::ws::WebSocket& socket) { Page(request, socket); });
    if (!http_.bind_to_port(options_.address, port)) {
        throw std::runtime_error("can't listen on " + options_.address + ":" + std::to_string(port) +
                                 " (another program may have the port)");
    }
    thread_ = std::thread([this] {
        http_.listen_after_bind();
        done_ = true;
    });
}

void Remote::Impl::Session::Stop(bool ending) {
    {
        std::lock_guard<std::mutex> lock(gate_->mutex);
        gate_->stopped = true;
    }
    gate_->changed.notify_all();
    for (const auto& connection : std::exchange(connections, {})) {
        Window* window = std::exchange(connection->window, nullptr);
        connection->Finish({});
        // (The App ending closes its windows without events.)
        if (window && !ending) std::exchange(connection->events, {}).onClosed();
    }
    http_.stop();
}

// Runs fn on the UI thread and waits for it. False, and fn may not have run: the server stopped.
bool Remote::Impl::Session::OnUi(std::function<void()> fn) {
    const auto done = std::make_shared<bool>(false);
    std::unique_lock<std::mutex> lock(gate_->mutex);
    if (gate_->stopped) return false;
    // (`keep`: a handler fn calls may destroy the Remote, and this session with it.)
    owner_.app->post([gate = gate_, keep = owner_.self, done, fn = std::move(fn)] {
        const auto kept = keep.lock();
        {
            std::lock_guard<std::mutex> checked(gate->mutex);
            if (!kept || gate->stopped) return;
        }
        Guarded("a browser's request", fn);
        {
            std::lock_guard<std::mutex> finished(gate->mutex);
            *done = true;
        }
        gate->changed.notify_all();
    });
    gate_->changed.wait(lock, [&] { return *done || gate_->stopped; });
    return *done;
}

// Every request first, before its body is read or a WebSocket made: who may, and the files.
Server::HandlerResponse Remote::Impl::Session::Before(const httplib::Request& request, httplib::Response& response) {
    constexpr auto kHandled = Server::HandlerResponse::Handled;
    response.set_header("X-Content-Type-Options", "nosniff");
    response.set_header("X-Frame-Options", "SAMEORIGIN");
    response.set_header("Referrer-Policy", "no-referrer");  // (a link's code stays here)
    response.set_header("Cache-Control", "no-cache");
    const auto refuse = [&](int status, const char* why) {
        response.status = status;
        response.set_content(why, "text/plain; charset=utf-8");
        return kHandled;
    };
    if (!options_.anyNetwork && !IsPrivate(request.remote_addr)) return refuse(403, "Only from the local network.");
    const std::string& path = request.path;
    if (path.empty() || path.front() != '/' || path.find('\0') != std::string::npos) return refuse(400, "No such page.");
    const bool in = LetIn(request);

    if (path == kBase) {  // the WebSocket: from a page of this server only
        const std::string origin = request.get_header_value("Origin");
        const size_t host = origin.find("://");
        if (!in || !httplib::detail::is_websocket_upgrade(request) || host == std::string::npos ||
            origin.substr(host + 3) != request.get_header_value("Host")) {
            return refuse(403, "Not from here.");
        }
        return Server::HandlerResponse::Unhandled;
    }
    if (request.method == "POST") {
        if (path == kBase + "/enter") {  // somebody unknown: a code's few bytes, said beforehand
            const std::string length = request.get_header_value("Content-Length");
            if (length.empty() || length.size() > 3 || request.has_header("Transfer-Encoding")) return refuse(413, "Too long.");
            return Server::HandlerResponse::Unhandled;
        }
        if (!in) return refuse(403, "The code is missing.");
        if (!StartsWith(path, kBase + "/")) return refuse(404, "No such page.");
        return Server::HandlerResponse::Unhandled;
    }
    if (request.method != "GET" && request.method != "HEAD") return refuse(405, "Not that way.");

    if (path == kBase + "/here") {
        response.status = 204;
        return kHandled;
    }
    if (path == kBase + "/enter.css" || path == kBase + "/enter.js") {
        const bool style = path.back() == 's' && path[path.size() - 2] == 's';
        response.set_content(WebFile(style ? "enter.css" : "enter.js"),
                             style ? "text/css; charset=utf-8" : "text/javascript; charset=utf-8");
        return kHandled;
    }
    if (path == kBase + "/enter") {  // (its answer loaded again)
        response.set_redirect("/", 303);
        return kHandled;
    }
    if (path == "/" && request.has_param("code")) {
        Enter(request, response, request.get_param_value("code"));
        return kHandled;
    }
    if (!in) {
        if (request.get_header_value("Accept").find("text/html") == std::string::npos) return refuse(403, "The code is missing.");
        AskForCode(response, {}, 200);
        return kHandled;
    }
    if (StartsWith(path, kBase + "/")) {
        PageRequest(request, response);
    } else {
        Files(request, response);
    }
    return kHandled;
}

// It shows the cookie.
bool Remote::Impl::Session::LetIn(const httplib::Request& request) const {
    std::string secret;
    {
        std::lock_guard<std::mutex> lock(secrets_->mutex);
        secret = secrets_->cookie;
    }
    const size_t count = request.get_header_value_count("Cookie");
    for (size_t i = 0; i < count; ++i) {
        const std::string all = request.get_header_value("Cookie", "", i);
        for (size_t start = 0; start < all.size();) {
            size_t end = std::min(all.find(';', start), all.size());
            while (start < end && all[start] == ' ') ++start;
            const std::string one = all.substr(start, end - start);
            if (StartsWith(one, cookieName_ + "=") && Same(one.substr(cookieName_.size() + 1), secret)) return true;
            start = end + 1;
        }
    }
    return false;
}

void Remote::Impl::Session::Enter(const httplib::Request& request, httplib::Response& response, const std::string& typed) {
    const auto now = Clock::now();
    bool right = false;
    std::string secret;
    {
        std::lock_guard<std::mutex> lock(wrongMutex_);
        for (auto it = wrong_.begin(); it != wrong_.end();) {
            it = now - it->second.since > std::chrono::minutes(1) ? wrong_.erase(it) : std::next(it);
        }
        const auto tried = wrong_.find(request.remote_addr);
        if (tried != wrong_.end() && tried->second.count >= kWrongCodes) {  // the right one neither
            response.set_header("Retry-After", "60");
            AskForCode(response, "Too many wrong codes. Try again in a minute.", 429);
            return;
        }
        {
            std::lock_guard<std::mutex> secrets(secrets_->mutex);
            right = Same(PlainCode(typed), secrets_->code);
            secret = secrets_->cookie;
        }
        if (!right) {
            Wrong& wrong = wrong_[request.remote_addr];
            if (wrong.count++ == 0) wrong.since = now;
        }
    }
    if (!right) {
        AskForCode(response, "That is not the code.", 403);
        return;
    }
    // Lax: with Strict a browser leaves it out after a link opened from another app, a camera's.
    response.set_header("Set-Cookie", cookieName_ + "=" + secret + "; Path=/; Max-Age=31536000; HttpOnly; SameSite=Lax");
    NoStore(response);
    response.set_redirect("/", 303);
}

void Remote::Impl::Session::AskForCode(httplib::Response& response, const std::string& say, int status) const {
    const std::string page = WebFile("enter.html");
    const std::pair<std::string, const std::string&> parts[] = {
        {"%NAME%", options_.name}, {"%HINT%", options_.hint}, {"%SAY%", say}};
    std::string text;
    for (size_t at = 0; at < page.size();) {
        const auto* part = std::find_if(std::begin(parts), std::end(parts), [&](const auto& p) {
            return page.compare(at, p.first.size(), p.first) == 0;
        });
        if (part == std::end(parts)) {
            text += page[at++];
        } else {
            text += EscapeHtml(part->second);
            at += part->first.size();
        }
    }
    response.status = status;
    NoStore(response);
    response.set_header("Content-Security-Policy",
                        "default-src 'none'; style-src 'self'; script-src 'self'; img-src data:; form-action 'self'; "
                        "frame-ancestors 'none'; base-uri 'none'");
    response.set_content(text, "text/html; charset=utf-8");
}

namespace {

// The core's answer as the server's. Its bytes aren't copied.
void Give(const detail::Response& from, httplib::Response& to) {
    if (from.status != 200) {
        to.status = from.status;
        to.set_content("No such file.", "text/plain; charset=utf-8");
        return;
    }
    if (from.size == 0) {
        to.set_content("", from.mimeType);
        return;
    }
    // (The status is left to the server: 206 for a part, which players ask for.)
    to.set_content_provider(from.size, from.mimeType,
                            [data = from.data, keep = from.keepAlive](size_t offset, size_t length, httplib::DataSink& sink) {
                                return sink.write(reinterpret_cast<const char*>(data) + offset, length);
                            });
}

}  // namespace

void Remote::Impl::Session::Files(const httplib::Request& request, httplib::Response& response) {
    if (request.path == "/" && !options_.page.empty() && options_.page != "/") {
        response.set_redirect(options_.page, 303);
        return;
    }
    const auto file = std::make_shared<detail::Response>();
    if (!OnUi([this, file, path = request.path] { detail::ServeFile(*owner_.app, path, *file); })) {
        response.status = 503;
        return;
    }
    if (request.path == "/uniapi/uniapi.js" && file->status == 200) {  // its transport first
        response.set_content(WebFile("remote.js") + "\n" + std::string(reinterpret_cast<const char*>(file->data), file->size),
                             file->mimeType);
        return;
    }
    Give(*file, response);
}

// A page's own requests: /uniapi/remote/<token>/uniapi/upload/...
void Remote::Impl::Session::PageRequest(const httplib::Request& request, httplib::Response& response) {
    const size_t start = kBase.size() + 1;
    const size_t end = request.target.find('/', start);
    const auto answer = std::make_shared<detail::Response>();
    if (end != std::string::npos && StartsWith(request.target, kBase + "/") &&
        request.target.compare(end, 8, "/uniapi/") == 0) {
        const auto asked = std::make_shared<detail::Request>();
        asked->method = request.method;
        asked->path = request.target.substr(end);
        asked->body.assign(request.body.begin(), request.body.end());
        if (!OnUi([this, asked, answer, token = request.target.substr(start, end - start)] {
                for (const auto& connection : connections) {
                    if (connection->window && Same(connection->token, token)) {
                        connection->events.onRequest(*asked, *answer);
                        return;
                    }
                }
            })) {
            response.status = 503;
            return;
        }
    }
    NoStore(response);
    Give(*answer, response);
}

// A page's connection, for as long as it lasts.
void Remote::Impl::Session::Page(const httplib::Request& request, httplib::ws::WebSocket& socket) {
    const auto connection = std::make_shared<Connection>();
    connection->address = request.remote_addr;
    connection->agent = request.get_header_value("User-Agent").substr(0, 300);
    connection->document = request.get_param_value("page").substr(0, 4096);
    connection->token = RandomSecret();
    if (!OnUi([this, connection] { Attach(connection); })) return;

    std::thread writer([connection, &socket] {
        for (;;) {
            std::string text;
            {
                std::unique_lock<std::mutex> lock(connection->mutex);
                connection->changed.wait(lock, [&] {
                    return connection->broken || connection->finished || !connection->queue.empty();
                });
                if (connection->broken || connection->queue.empty()) break;
                text = std::move(connection->queue.front());
                connection->queue.pop_front();
                connection->queued -= text.size() + kEach;
            }
            if (!socket.send(text)) break;
        }
        socket.close();  // which ends the reading below
    });

    std::string text;
    for (;;) {
        const auto read = socket.read(text);
        if (read == httplib::ws::Fail) break;
        if (read != httplib::ws::Text || text.empty()) continue;
        if (text == "p") {  // answered here: the page asks whether the app's computer is there
            connection->Push("p");
            continue;
        }
        if (text.front() != '{') continue;
        const size_t size = text.size() + kEach;
        {
            std::unique_lock<std::mutex> lock(connection->mutex);
            connection->changed.wait(lock, [&] {
                return connection->unread < kMostUnread || connection->finished || connection->broken;
            });
            if (connection->finished || connection->broken) continue;
            connection->unread += size;
        }
        std::lock_guard<std::mutex> lock(gate_->mutex);
        if (gate_->stopped) break;
        owner_.app->post([connection, size, text = std::move(text)] {
            {
                std::lock_guard<std::mutex> taken(connection->mutex);
                connection->unread -= size;
            }
            connection->changed.notify_all();
            if (!connection->window) return;
            const auto onMessage = connection->events.onMessage;  // a copy: a handler may stop all this
            onMessage(text);
        });
        text.clear();
    }
    connection->Finish({});
    writer.join();
    OnUi([this, connection] { Gone(connection.get()); });
}

// On the UI thread: the App's window for a page that connects.
void Remote::Impl::Session::Attach(const std::shared_ptr<Connection>& connection) {
    if (connections.size() >= size_t(options_.maxBrowsers)) {
        connection->Finish("f");
        return;
    }
    Window& window = detail::AttachWindow(*owner_.app, options_.allow, [&](detail::BackendEvents events) {
        connection->events = std::move(events);
        // Window::close(): out of the handler that calls it, as a native window goes.
        return std::make_unique<RemoteWindow>(connection, [impl = owner_.self, app = owner_.app](Connection* closing) {
            app->post([impl, closing] {
                const auto remote = impl.lock();
                if (remote && remote->session) remote->session->Gone(closing);
            });
        });
    });
    Impl& owner = owner_;  // (the handler below may end this session)
    connection->window = &window;
    connections.push_back(connection);
    connection->Push("t" + connection->token);  // before anything the App says
    connection->events.onReady(false);
    connection->events.onDocument(connection->document);
    if (owner.owner && owner.owner->onBrowser) {
        auto handler = owner.owner->onBrowser;  // a copy: it may replace itself
        Guarded("Remote::onBrowser", [&] { handler(window); });
    }
    owner.Changed();
}

void Remote::Impl::Session::Gone(Connection* connection) {
    const auto it = std::find_if(connections.begin(), connections.end(), [&](const auto& c) { return c.get() == connection; });
    if (it == connections.end()) return;
    Impl& owner = owner_;  // (the handlers onClosed calls may end this session)
    const std::shared_ptr<Connection> kept = *it;
    connections.erase(it);
    kept->Finish({});
    if (std::exchange(kept->window, nullptr)) std::exchange(kept->events, {}).onClosed();
    owner.Changed();
}

// ----------------------------------------------------------------------------------------
// Remote

namespace {

// The file shared by every Remote of the program, each under its name.
json ReadKept() {
    const std::filesystem::path file = detail::ConfigFile("uniapi-remote.json");
    if (file.empty()) return json::object();
    std::ifstream in(file, std::ios::binary);
    if (!in) return json::object();
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json kept = json::parse(text, nullptr, false);
    return kept.is_object() ? kept : json::object();
}

bool IsPort(int port) { return port > 0 && port <= 65535; }

}  // namespace

void Remote::Impl::Load() {
    secrets->code = RandomCode();
    secrets->cookie = RandomSecret();
    if (options.remember.empty()) return;
    const json all = ReadKept();
    const auto kept = all.find(options.remember);
    if (kept == all.end() || !kept->is_object()) {
        Save();
        return;
    }
    try {
        const int port = kept->value("port", options.port);
        const std::string code = PlainCode(kept->value("code", std::string()));
        const std::string cookie = kept->value("cookie", std::string());
        wasOn = on = kept->value("on", false);
        if (IsPort(port)) options.port = port;
        if (code.size() == kCodeSigns && cookie.size() == secrets->cookie.size()) {
            secrets->code = code;
            secrets->cookie = cookie;
        }
    } catch (const json::exception&) {
        // a field of the wrong type: new ones
    }
    Save();
}

void Remote::Impl::Save() const {
    if (options.remember.empty()) return;
    const std::filesystem::path file = detail::ConfigFile("uniapi-remote.json");
    if (file.empty()) return;
    json all = ReadKept();
    {
        std::lock_guard<std::mutex> lock(secrets->mutex);
        all[options.remember] = {{"on", on}, {"port", options.port}, {"code", secrets->code}, {"cookie", secrets->cookie}};
    }
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    // Whole or not at all: a file of its own, then put in place. The user's alone before the code is in it.
    std::filesystem::path temp = file;
    temp += ".tmp";
    std::filesystem::remove(temp, error);
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        std::filesystem::permissions(temp, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, error);
        out << all.dump(2, ' ', false, json::error_handler_t::replace);
        if (!out.flush()) return;
    }
    std::filesystem::rename(temp, file, error);
    if (error) std::filesystem::remove(temp, error);
}

// onChange, a moment later and once for several changes.
void Remote::Impl::Changed() {
    if (changePosted || !app) return;
    changePosted = true;
    app->post([weak = self] {
        const auto impl = weak.lock();
        if (!impl) return;
        impl->changePosted = false;
        if (!impl->owner || !impl->app || !impl->owner->onChange) return;
        auto handler = impl->owner->onChange;  // a copy: it may replace itself
        Guarded("Remote::onChange", handler);
    });
}

void Remote::Impl::Stop(bool ending) {
    if (!session) return;
    std::unique_ptr<Session> last = std::move(session);  // (before the handlers it calls)
    last->Stop(ending);
    stopped.push_back(std::move(last));
}

// The App ends, or the Remote: its threads too, which post to the App.
void Remote::Impl::End() {
    Stop(true);
    stopped.clear();
    app = nullptr;
}

Remote::Remote(App& app, RemoteOptions options) : impl_(std::make_shared<Impl>()) {
    if (!IsPort(options.port)) throw std::invalid_argument("RemoteOptions::port is no port");
    if (options.maxBrowsers < 1) throw std::invalid_argument("RemoteOptions::maxBrowsers must be at least 1");
    if (!options.page.empty() && options.page.front() != '/') throw std::invalid_argument("RemoteOptions::page must start with '/'");
    for (const std::string& name : options.allow) {
        const size_t star = name.find('*');
        if (star != std::string::npos && star + 1 != name.size()) {
            throw std::invalid_argument("RemoteOptions::allow: a '*' stands at the end only");
        }
    }
    Impl& impl = *impl_;
    impl.self = impl_;
    impl.owner = this;
    impl.app = &app;
    impl.options = std::move(options);
    if (impl.options.name.empty()) impl.options.name = detail::OptionsOf(app).title;
    impl.Load();
    impl.endingStep = detail::AddEndingStep(app, [weak = impl.self] {
        if (const auto self = weak.lock()) {
            self->endingStep = 0;  // being run: nothing to unregister
            self->End();
        }
    });
}

Remote::~Remote() {
    Impl& impl = *impl_;
    impl.owner = nullptr;
    if (!impl.app) return;
    detail::RemoveEndingStep(*impl.app, impl.endingStep);
    impl.Stop(false);
    impl.End();
}

void Remote::start() {
    Impl& impl = *impl_;
    if (!impl.app) throw std::runtime_error("the App has ended");
    if (impl.session) return;
    impl.stopped.erase(std::remove_if(impl.stopped.begin(), impl.stopped.end(), [](const auto& s) { return s->Done(); }),
                       impl.stopped.end());
    impl.session = std::make_unique<Impl::Session>(impl, impl.options.port);
    impl.on = true;
    impl.Save();
    impl.Changed();
}

void Remote::stop() {
    const auto keep = impl_;  // (a handler called may destroy this Remote)
    Impl& impl = *keep;
    if (!impl.app || !impl.session) return;
    impl.on = false;
    impl.Save();
    impl.Stop(false);
    impl.Changed();
}

bool Remote::running() const { return impl_->session != nullptr; }
bool Remote::wasOn() const { return impl_->wasOn; }
int Remote::port() const { return impl_->options.port; }

void Remote::setPort(int port) {
    const auto keep = impl_;  // (as in stop)
    Impl& impl = *keep;
    if (!IsPort(port)) throw std::invalid_argument("no port: " + std::to_string(port));
    if (!impl.app || port == impl.options.port) return;
    if (impl.session) {
        auto next = std::make_unique<Impl::Session>(impl, port);  // (throws: the old one stays)
        impl.Stop(false);
        if (!impl.app) return next->Stop(true);  // (a handler destroyed this Remote)
        impl.session = std::move(next);
    }
    impl.options.port = port;
    impl.Save();
    impl.Changed();
}

std::string Remote::code() const {
    std::lock_guard<std::mutex> lock(impl_->secrets->mutex);
    return impl_->secrets->code.substr(0, kCodeSigns / 2) + "-" + impl_->secrets->code.substr(kCodeSigns / 2);
}

void Remote::newCode() {
    const auto keep = impl_;  // (as in stop)
    Impl& impl = *keep;
    {
        std::lock_guard<std::mutex> lock(impl.secrets->mutex);
        impl.secrets->code = RandomCode();
        impl.secrets->cookie = RandomSecret();
    }
    impl.Save();
    if (impl.session) {
        for (const auto& connection : std::vector<std::shared_ptr<Connection>>(impl.session->connections)) {
            if (!impl.session) break;  // (a handler of a page that went stopped it)
            impl.session->Gone(connection.get());
        }
    }
    impl.Changed();
}

std::vector<std::string> Remote::urls() const {
    const RemoteOptions& options = impl_->options;
    std::vector<std::string> urls;
    for (const std::string& address : options.address == "0.0.0.0" ? Addresses() : std::vector<std::string>{options.address}) {
        urls.push_back("http://" + address + ":" + std::to_string(options.port));
    }
    return urls;
}

std::string Remote::link() const {
    const std::vector<std::string> all = urls();
    if (all.empty()) return {};
    std::lock_guard<std::mutex> lock(impl_->secrets->mutex);
    return all.front() + "/?code=" + impl_->secrets->code;
}

std::string Remote::qr() const {
    const std::string text = link();
    return text.empty() ? std::string() : qrSvg(text);
}

std::vector<RemoteBrowser> Remote::browsers() const {
    std::vector<RemoteBrowser> browsers;
    if (!impl_->session) return browsers;
    for (const auto& connection : impl_->session->connections) {
        browsers.push_back({connection->window, connection->address, connection->agent});
    }
    return browsers;
}

}  // namespace uniapi
