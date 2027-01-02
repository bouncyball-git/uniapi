// Copyright (C) 2027 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The remote test: uniapi::Remote's server asked over the network as a browser would and as it
// shouldn't (the code, the cookie, where a connection comes from, what it may use), a page's
// calls, binary data, streams, the limits, what is remembered, two phones and the app's window
// following each other, and the C API; on 127.0.0.1, the phones on Linux over this computer's address
// in the network (elsewhere a firewall would ask). Exits with 0 when every check passes.
//
//   uniapi_remote_test                 with cpp-httplib's client in place of a browser
//   uniapi_remote_test --browser <program>  the page web/browser.html in that browser (Chrome,
//                                      Chromium, Edge, Firefox), started without a window
//   uniapi_remote_test --serve         the same for a browser of yours, a phone's: prints the link
//                                      and waits

#include <uniapi/remote.h>
#include <uniapi/remote.hpp>
#include <uniapi/uniapi.hpp>

#include "c/c_internal.hpp"

#include <httplib.h>

#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

UNIAPI_ASSETS(remote_test_web);

namespace {

namespace fs = std::filesystem;
namespace ws = httplib::ws;
using namespace std::chrono_literals;
using uniapi::Bytes;
using uniapi::json;
using uniapi::Remote;
using uniapi::RemoteOptions;
using uniapi::Window;

std::atomic<int> passed{0}, failed{0};

bool Check(const std::string& name, bool ok, const std::string& detail = {}) {
    ok ? ++passed : ++failed;
    std::printf("%s%s%s\n", ok ? "  pass  " : "  FAIL  ", name.c_str(), ok || detail.empty() ? "" : (": " + detail).c_str());
    std::fflush(stdout);
    return ok;
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

bool WaitFor(const std::function<bool()>& done, std::chrono::milliseconds timeout = 10s) {
    const auto start = std::chrono::steady_clock::now();
    while (!done()) {
        if (std::chrono::steady_clock::now() - start > timeout) return false;
        std::this_thread::sleep_for(10ms);
    }
    return true;
}

int AnyPort() {
    std::random_device device;
    return std::uniform_int_distribution<int>(20000, 45000)(device);
}

// The app under test and what the test's thread does with it, on the UI thread.
struct Tested {
    uniapi::App& app;
    uniapi::Stream& meter;
    std::atomic<int> changes{0};
    std::mutex mutex;
    std::vector<std::string> log;  // what the App saw of browsers' windows
    std::vector<json> reports, returns;
    std::vector<size_t> put;  // into the sink "pixels"
    std::vector<uniapi::Reply> never;
    std::function<void()> inside;  // what a page's call to "inside" does
    double volume = 0.5;           // what the pages of CheckPhones share

    void Log(const std::string& line) {
        std::lock_guard<std::mutex> lock(mutex);
        log.push_back(line);
    }
    bool Logged(const std::string& line) {
        std::lock_guard<std::mutex> lock(mutex);
        return std::find(log.begin(), log.end(), line) != log.end();
    }
    template <typename F>
    auto Ui(F fn) -> decltype(fn()) {
        auto task = std::make_shared<std::packaged_task<decltype(fn())()>>(std::move(fn));
        auto result = task->get_future();
        app.post([task] { (*task)(); });
        return result.get();
    }
    // A port nobody has: the Remote started on it.
    void Start(Remote& remote) {
        for (int i = 0;; ++i) {
            try {
                Ui([&] {
                    if (i) remote.setPort(AnyPort());
                    remote.start();
                });
                return;
            } catch (const std::runtime_error&) {
                if (i == 20) throw;
            }
        }
    }
    void Watch(Remote& remote) {
        remote.onChange = [this] { ++changes; };
        remote.onBrowser = [this](Window& window) {
            Log("browser " + std::string(window.remote() ? "remote" : "not remote"));
            window.onConnect = [this](const std::string& page) { Log("connect " + page); };
            window.onDisconnect = [this](const std::string& page) { Log("disconnect " + page); };
            window.onClosed = [this] { Log("closed"); };
            meter.addWindow(window);
            uniapi::Sink& sink = window.sink("pixels", 4096, 2);
            sink.onData = [this, &sink](const uniapi::Sink::Slot& slot, const json&) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    put.push_back(slot.size >= 1000 && slot.data[999] == 9 ? slot.size : 0);
                }
                sink.release(slot);
            };
        };
    }
};

// A browser as the test plays it: its cookie, and a page's connection.
struct Client {
    explicit Client(int port, const std::string& address = "127.0.0.1") : port(port), address(address), http(address, port) {
        http.set_read_timeout(10, 0);
    }

    std::string Host() const { return address + ":" + std::to_string(port); }
    httplib::Headers Head(bool html = false) const {
        httplib::Headers headers;
        if (!cookie.empty()) headers.emplace("Cookie", "other=1; " + cookie);
        if (html) headers.emplace("Accept", "text/html,*/*");
        return headers;
    }
    // Shows the code: what comes back, and the cookie if there is one.
    httplib::Result Enter(const std::string& code) {
        httplib::Result result = http.Post("/uniapi/remote/enter", httplib::Params{{"code", code}});
        if (result && result->has_header("Set-Cookie")) {
            const std::string set = result->get_header_value("Set-Cookie");
            cookie = set.substr(0, set.find(';'));
        }
        return result;
    }
    int Status(const std::string& path) {
        auto result = http.Get(path, Head());
        return result ? result->status : -1;
    }

    bool Connect(const std::string& page = "/index.html", const std::string& origin = "same") {
        httplib::Headers headers = Head();
        if (!origin.empty()) headers.emplace("Origin", origin == "same" ? "http://" + Host() : origin);
        socket = std::make_unique<ws::WebSocketClient>("ws://" + Host() + "/uniapi/remote?page=" + page, headers);
        socket->set_read_timeout(10, 0);
        return bool(socket->connect());
    }
    std::string Read() {  // "": the connection ended, or nothing came
        std::string text;
        return socket->read(text) == ws::Text ? text : std::string();
    }
    // The next message of this kind ("t" of it); others are kept.
    json Next(const std::string& kind) {
        for (size_t i = 0; i < kept.size(); ++i) {
            if (kept[i].value("t", "") == kind) {
                json message = kept[i];
                kept.erase(kept.begin() + std::ptrdiff_t(i));
                return message;
            }
        }
        for (;;) {
            const std::string text = Read();
            if (text.empty()) return json::object();
            if (text.front() != '{') {
                others.push_back(text);
                continue;
            }
            json message = json::parse(text);
            if (message.value("t", "") == kind) return message;
            kept.push_back(std::move(message));
        }
    }
    // The next that isn't the App's but the transport's own; "": the connection ended.
    std::string NextOther() {
        for (;;) {
            if (!others.empty()) {
                const std::string text = others.front();
                others.erase(others.begin());
                return text;
            }
            const std::string text = Read();
            if (text.empty()) return text;
            if (text.front() == '{') {
                kept.push_back(json::parse(text));
            } else {
                others.push_back(text);
            }
        }
    }
    void Send(const json& message) { socket->send(message.dump()); }
    // A page that said hello and is ready.
    bool Open(const std::string& page = "/index.html") {
        if (!Connect(page)) return false;
        const std::string first = Read();
        if (first.empty() || first.front() != 't') return false;
        token = first.substr(1);
        Send({{"t", "hello"}, {"page", "client"}});
        welcome = Next("welcome");
        if (!welcome.contains("session")) return false;
        Send({{"t", "ready"}});
        return true;
    }
    json Call(const std::string& fn, const json& args, bool uploads = false) {
        json message = {{"t", "call"}, {"id", ++calls}, {"fn", fn}, {"args", args}};
        if (uploads) message["uploads"] = true;
        Send(message);
        for (;;) {
            json result = Next("result");
            if (result.empty() || result.value("id", 0) == calls) return result;
        }
    }
    std::string Own(const std::string& path) const { return "/uniapi/remote/" + token + path; }

    int port;
    std::string address;
    httplib::Client http;
    std::string cookie, token;
    std::unique_ptr<ws::WebSocketClient> socket;
    json welcome;
    std::vector<json> kept;
    std::vector<std::string> others;
    int calls = 0;
};

// --- What the server answers ------------------------------------------------------------------

void CheckServer(Tested& t, Remote& remote) {
    const int port = remote.port();
    const std::string code = t.Ui([&] { return remote.code(); });
    Check("running", t.Ui([&] { return remote.running(); }));
    Check("a code of 4 and 4 signs", code.size() == 9 && code[4] == '-', code);

    Client stranger(port);
    auto page = stranger.http.Get("/", stranger.Head(true));
    Check("without the code: the page that asks for it", page && page->status == 200 && Has(page->body, "name=\"code\"") | Has(page->body, "name=code"));
    Check("the name and hint on it, as text", page && Has(page->body, "Mixer &lt;1&gt;") && Has(page->body, "Options &amp; Remote"), page ? page->body : "");
    Check("nothing but its own on that page", page && Has(page->get_header_value("Content-Security-Policy"), "default-src 'none'"));
    Check("its style", stranger.Status("/uniapi/remote/enter.css") == 200);
    Check("its script", stranger.Status("/uniapi/remote/enter.js") == 200);
    Check("whether it is there", stranger.Status("/uniapi/remote/here") == 204);
    Check("no file without the code", stranger.Status("/index.js") == 403);
    Check("no library without the code", stranger.Status("/uniapi/uniapi.js") == 403);
    Check("no connection without the code", !stranger.Connect());
    auto upload = stranger.http.Post("/uniapi/remote/x/uniapi/upload/1/1", std::string(1000, 'x'), "application/octet-stream");
    Check("no upload without the code", upload && upload->status == 403, upload ? std::to_string(upload->status) : "no answer");
    auto big = stranger.http.Post("/uniapi/remote/enter", std::string(100000, 'x'), "application/x-www-form-urlencoded");
    Check("no long code", !big || big->status == 413, big ? std::to_string(big->status) : "");
    auto put = stranger.http.Put("/index.html", "x", "text/plain");
    Check("no PUT", put && put->status == 405, put ? std::to_string(put->status) : "no answer");

    stranger.cookie = "uniapi_" + std::to_string(port) + "=" + std::string(40, '0');
    Check("no made-up cookie", stranger.Status("/index.html") == 403);
    stranger.cookie.clear();
    auto wrong = stranger.Enter("AAAA-AAAA");
    Check("a wrong code", wrong && wrong->status == 403 && Has(wrong->body, "not the code") && stranger.cookie.empty());

    Client client(port);
    std::string typed = " " + code + " ";
    for (char& c : typed) c = char(std::tolower(static_cast<unsigned char>(c)));
    auto right = client.Enter(typed);
    Check("the code, in small letters", right && right->status == 303 && right->get_header_value("Location") == "/" && !client.cookie.empty());
    const std::string set = right ? right->get_header_value("Set-Cookie") : "";
    Check("the cookie is the server's alone", Has(set, "HttpOnly") && Has(set, "SameSite=Lax"), set);
    Check("the cookie is not the code", !Has(set, code.substr(0, 4)) || !Has(set, code.substr(5)));
    Client linked(port);
    auto link = linked.http.Get("/?code=" + code.substr(0, 4) + code.substr(5), linked.Head(true));
    Check("the link with the code", link && link->status == 303 && link->has_header("Set-Cookie"));

    auto first = client.http.Get("/", client.Head(true));
    Check("the page a browser starts with", first && first->status == 303 && first->get_header_value("Location") == "/browser.html");
    auto index = client.http.Get("/index.html", client.Head());
    Check("the app's files", index && index->status == 200 && Has(index->body, "uniapi.js") && Has(index->get_header_value("Content-Type"), "text/html"));
    auto library = client.http.Get("/uniapi/uniapi.js", client.Head());
    Check("the library with its transport", library && library->status == 200 && Has(library->body, "__uniapiRemote=") | Has(library->body, "__uniapiRemote =") &&
          Has(library->body, "connect"));
    auto head = client.http.Head("/index.html", client.Head());
    Check("HEAD", head && head->status == 200 && head->body.empty());
    httplib::Headers part = client.Head();
    part.emplace("Range", "bytes=0-8");
    auto range = client.http.Get("/index.html", part);
    Check("a part of a file", range && range->status == 206 && range->body.size() == 9, range ? std::to_string(range->status) : "");
    Check("no file that isn't there", client.Status("/nothing.html") == 404);
    Check("nothing outside", client.Status("/../main.cpp") != 200 && client.Status("/%2e%2e/%2e%2e/etc/passwd") != 200 &&
          client.Status("//etc/passwd") != 200 && client.Status("/index.html%00.js") != 200);

    Check("no connection from another site", !client.Connect("/index.html", "http://evil.example"));
    Check("no connection from another port", !client.Connect("/index.html", "http://127.0.0.1:1"));
    Check("no connection from nowhere", !client.Connect("/index.html", ""));
}

// --- A page -------------------------------------------------------------------------------------

void CheckPage(Tested& t, Remote& remote) {
    Client client(remote.port());
    client.Enter(t.Ui([&] { return remote.code(); }));
    if (!Check("a page connects", client.Open("/index.html"))) return;
    Check("no shared memory", client.welcome.value("sharedMemory", true) == false);
    Check("onBrowser, before it connects", WaitFor([&] { return t.Logged("connect client"); }) && t.Logged("browser remote"));
    Check("browsers()", t.Ui([&] {
        const auto browsers = remote.browsers();
        return browsers.size() == 1 && browsers[0].address == "127.0.0.1" && browsers[0].window && browsers[0].window->remote();
    }));
    Check("windows() has it", t.Ui([&] {
        int remotes = 0;
        for (Window* window : t.app.windows()) remotes += window->remote();
        return remotes == 1 && !t.app.remote();
    }));
    Check("onChange", WaitFor([&] { return t.changes > 0; }));

    json answer = client.Call("add", {2, 3});
    Check("a call", answer.value("ok", false) && answer["value"] == 5, answer.dump());
    answer = client.Call("who", json::array());
    Check("sender() is its window", answer.value("value", "") == "remote", answer.dump());
    answer = client.Call("secret", json::array());
    Check("not a function it may not use", !answer.value("ok", true) && Has(answer.value("error", ""), "may not call"), answer.dump());
    answer = client.Call("nothing.there", json::array());
    Check("nor learn which there are", !answer.value("ok", true) && Has(answer.value("error", ""), "may not call"), answer.dump());
    client.Send({{"t", "event"}, {"name", "quiet"}, {"data", 1}});
    client.Send({{"t", "event"}, {"name", "loud"}, {"data", 1}});
    Check("an event it may send, not another", WaitFor([&] { return t.Logged("loud"); }) && !t.Logged("quiet"));
    client.socket->send("p");
    Check("whether the app is there", client.NextOther() == "p");

    // Binary data.
    std::string bytes(300000, 0);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = char(i * 7);
    const std::string session = client.welcome["session"].dump();
    auto upload = client.http.Post(client.Own("/uniapi/upload/" + session + "/1"), client.Head(), bytes, "application/octet-stream");
    Check("an upload", upload && upload->status == 200, upload ? std::to_string(upload->status) : "no answer");
    auto other = client.http.Post("/uniapi/remote/" + std::string(40, 'a') + "/uniapi/upload/" + session + "/2", client.Head(), bytes, "application/octet-stream");
    Check("no upload without the page's token", other && other->status == 404, other ? std::to_string(other->status) : "no answer");
    answer = client.Call("echo", json::array({{{"$uniapi.upload", 1}}}), true);
    const std::string token = answer.contains("value") ? answer["value"].value("$uniapi.download", "") : "";
    auto download = client.http.Get(client.Own("/uniapi/download/" + token), client.Head());
    Check("binary data both ways", download && download->status == 200 && download->body == bytes, answer.dump().substr(0, 200));

    // C++ to the page.
    auto call = std::make_shared<std::promise<json>>();
    t.Ui([&] {
        Window* window = remote.browsers()[0].window;
        window->emit("hello", {{"text", "hi"}});
        window->call("twice", {21}, [call](uniapi::Result result) { call->set_value(result.ok ? result.value : json(result.error)); });
    });
    Check("an event to it", client.Next("event")["data"]["text"] == "hi");
    const json asked = client.Next("call");
    client.Send({{"t", "result"}, {"id", asked["id"]}, {"ok", true}, {"value", 42}});
    Check("a call to it", asked.value("fn", "") == "twice" && call->get_future().get() == 42);

    // The stream: the app's own page gets every frame, whatever this one does with its copies.
    const auto frames = [&] {
        auto count = std::make_shared<std::promise<int>>();
        t.Ui([&] { t.app.call("frames", json::array(), [count](uniapi::Result r) { count->set_value(r.ok && r.value.is_number() ? r.value.get<int>() : -1); }); });
        return count->get_future().get();
    };
    const int before = frames();
    const auto publish = [&](int n) {
        return t.Ui([&] {
            uniapi::Stream::Slot slot;
            if (!t.meter.acquire(slot)) return false;
            std::fill(slot.data, slot.data + 64, uint8_t(n));
            return t.meter.publish(slot, 64, n);
        });
    };
    int sent = 0;
    for (int n = 1; n <= 10; ++n) {
        if (WaitFor([&] { return publish(n); }, 5s)) ++sent;
    }
    Check("a page that hands nothing back holds nothing up", sent == 10 && WaitFor([&] { return frames() == before + 10; }), std::to_string(sent));
    const json one = client.Next("frame"), two = client.Next("frame");
    Check("it has its copies", one["meta"] == 1 && two["meta"] == 2 && one["slot"] != two["slot"], one.dump() + two.dump());
    const auto frame = [&](const json& f) {
        auto result = client.http.Get(client.Own("/uniapi/stream/meter/" + f["slot"].dump()), client.Head());
        return result && result->status == 200 ? result->body : std::string();
    };
    Check("a frame's bytes, as they were", frame(one) == std::string(64, 1) && frame(two) == std::string(64, 2));
    client.Send({{"t", "release"}, {"stream", "meter"}, {"id", one["id"]}, {"slot", one["slot"]}});
    const json latest = client.Next("frame");
    Check("then the newest, not those between", latest["meta"] == 10 && frame(latest) == std::string(64, 10), latest.dump());

    t.Ui([&] { remote.browsers()[0].window->navigate("/browser.html?x=1"); });
    Check("navigate()", client.NextOther() == "g/browser.html?x=1");
}

void CheckEnds(Tested& t, Remote& remote) {
    Check("a page that went: closed", WaitFor([&] { return t.Logged("closed") && t.Logged("disconnect client"); }) &&
          WaitFor([&] { return t.Ui([&] { return remote.browsers().empty() && t.app.windows().empty(); }); }));

    const std::string code = t.Ui([&] { return remote.code(); });
    Client first(remote.port()), second(remote.port()), third(remote.port());
    for (Client* client : {&first, &second, &third}) client->Enter(code);
    Check("two pages", first.Open() && second.Open());
    Check("not one more than maxBrowsers", third.Connect() && third.Read() == "f" && third.Read().empty());
    t.Ui([&] { remote.browsers()[0].window->close(); });
    Check("Window::close()", first.NextOther() == "c" && first.NextOther().empty());
    Check("its window is gone", WaitFor([&] { return t.Ui([&] { return remote.browsers().size() == 1 && t.app.windows().size() == 1; }); }));

    // A new code.
    t.Ui([&] { remote.newCode(); });
    Check("a new code", t.Ui([&] { return remote.code(); }) != code);
    Check("ends the connections", second.Read().empty() && t.Ui([&] { return remote.browsers().empty(); }));
    Check("and the cookies", second.Status("/index.html") == 403);

    // The limit.
    Client known(remote.port()), guesser(remote.port());
    known.Enter(t.Ui([&] { return remote.code(); }));
    int refused = 0;
    for (int i = 0; i < 10; ++i) {
        auto result = guesser.Enter("WRONG-" + std::to_string(i));
        refused += result && result->status == 403;
    }
    auto late = guesser.Enter(t.Ui([&] { return remote.code(); }));
    // (Nine here: CheckServer's wrong one was the first.)
    Check("ten wrong codes, then none for a minute", refused == 9 && late && late->status == 429, std::to_string(refused));
    Check("who is in stays in", known.Status("/index.html") == 200);

    // The port.
    const int port = remote.port();
    RemoteOptions options;
    options.address = "127.0.0.1";
    options.port = port;
    std::string error;
    t.Ui([&] {
        Remote same(t.app, options);
        try {
            same.start();
        } catch (const std::runtime_error& e) {
            error = e.what();
        }
        Check("not on a port that is taken", !same.running() && Has(error, std::to_string(port)), error);
    });
    Client page(port);
    page.cookie = known.cookie;
    Check("a page for the end", page.Open());
    const auto begin = std::chrono::steady_clock::now();
    t.Ui([&] { remote.stop(); });
    Check("stop() doesn't wait", std::chrono::steady_clock::now() - begin < 500ms);
    Check("stop() ends the connection", page.Read().empty() && !t.Ui([&] { return remote.running(); }));
    Client nobody(port);
    Check("nobody there", nobody.Status("/uniapi/remote/here") == -1);
    t.Ui([&] { remote.start(); });
    Client again(port);
    again.cookie = known.cookie;
    Check("start() again, the cookie still good", again.Status("/index.html") == 200 && again.Open());
    for (int i = 0, moved = 0; i < 20 && !moved; ++i) {
        try {
            t.Ui([&] { remote.setPort(AnyPort()); });
            moved = 1;
        } catch (const std::runtime_error&) {}
    }
    Client there(remote.port());
    Check("setPort()", remote.port() != port && nobody.Status("/uniapi/remote/here") == -1 && there.Status("/uniapi/remote/here") == 204);
}

// Two phones and the app's own window, as in examples/uniapi_remote: a volume set on one page is
// heard by the others.
void CheckPhones(Tested& t) {
    RemoteOptions options;
#ifndef __linux__
    options.address = "127.0.0.1";  // a firewall would ask
#endif
    options.port = AnyPort();
    options.allow = {"volume", "setVolume"};
    std::unique_ptr<Remote> remote = t.Ui([&] { return std::make_unique<Remote>(t.app, options); });
    t.Start(*remote);
    const int port = remote->port();
    // The address in the link and the QR code. A computer in no network has none, and one with a
    // public address only doesn't answer there.
    std::string address = "127.0.0.1", link;
    const std::vector<std::string> urls = t.Ui([&] { return remote->urls(); });
    if (!urls.empty()) {
        address = urls[0].substr(7, urls[0].rfind(':') - 7);
        link = t.Ui([&] { return remote->link(); });
        const int there = Client(port, address).Status("/uniapi/remote/here");
        if (there == 403) address = "127.0.0.1";
        Check("phones: the app at " + urls[0], there == 204 || there == 403, std::to_string(there));
        Check("phones: the link goes there", link.rfind(urls[0] + "/?code=", 0) == 0, link);
        link = link.substr(urls[0].size());
    }
    if (link.empty()) link = "/?code=" + t.Ui([&] { return remote->code(); });

    Client one(port, address), two(port, address);
    for (Client* phone : {&one, &two}) {
        auto in = phone->http.Get(link, phone->Head(true));
        const std::string set = in ? in->get_header_value("Set-Cookie") : "";
        phone->cookie = set.substr(0, set.find(';'));
    }
    if (!Check("phones: two come in by the link", one.Open() && two.Open())) return;
    // (An answer: the App has heard that the page is ready. An event before that would be dropped.)
    Check("phones: both read the volume", one.Call("volume", json::array()).value("value", 0.0) == 0.5 && two.Call("volume", json::array()).value("value", 0.0) == 0.5);
    Check("phones: browsers() has their address", t.Ui([&] {
        const auto browsers = remote->browsers();
        return browsers.size() == 2 && browsers[0].address == address && browsers[1].address == address;
    }));
    const auto heard = [](Client& phone) {
        const json event = phone.Next("event");
        return event.value("name", "") == "volume" && event["data"].is_number() ? event["data"].get<double>() : -1;
    };
    const auto window = [&](double volume) {  // the app's own page has heard it
        return WaitFor([&] {
            auto value = std::make_shared<std::promise<double>>();
            t.Ui([&] { t.app.call("heard", json::array(), [value](uniapi::Result r) { value->set_value(r.ok && r.value.is_number() ? r.value.get<double>() : -1); }); });
            return value->get_future().get() == volume;
        });
    };
    Check("phones: one sets the volume", one.Call("setVolume", {0.8}).value("ok", false));
    Check("phones: the other hears it", heard(two) == 0.8);
    Check("phones: and the app's window", window(0.8));
    Check("phones: not the one that set it", one.Call("volume", json::array()).value("value", 0.0) == 0.8 && one.kept.empty());
    Check("phones: and the other way", two.Call("setVolume", {0.3}).value("ok", false) && heard(one) == 0.3 && window(0.3));
    Check("phones: none does what is the window's", !one.Call("secret", json::array()).value("ok", true));

    // One is locked, and misses something.
    one.socket.reset();
    Check("phones: one is gone", WaitFor([&] { return t.Ui([&] { return remote->browsers().size() == 1; }); }));
    Check("phones: the rest goes on", two.Call("setVolume", {0.6}).value("ok", false) && window(0.6));
    Check("phones: back without the code, as it is now", one.Open() && one.Call("volume", json::array()).value("value", 0.0) == 0.6);

    t.Ui([&] { remote.reset(); });
    Check("phones: both hear the end", one.Read().empty() && two.Read().empty());
}

void CheckKept(Tested& t, const fs::path& config) {
    RemoteOptions options;
    options.address = "127.0.0.1";
    options.remember = "test";
    std::string code;
    int port = 0;
    {
        auto first = t.Ui([&] { return std::make_unique<Remote>(t.app, options); });
        Check("not on by itself", !first->running() && !first->wasOn());
        t.Start(*first);
        code = first->code();
        port = first->port();
        t.Ui([&] { first.reset(); });
    }
    fs::path file;
    for (const auto& entry : fs::recursive_directory_iterator(config)) {
        if (entry.path().filename() == "uniapi-remote.json") file = entry.path();
    }
    Check("its file", !file.empty());
#ifndef _WIN32
    Check("the user's alone", !file.empty() && (fs::status(file).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
    t.Ui([&] {
        Remote second(t.app, options);
        Check("the code and port of the last run", second.code() == code && second.port() == port && second.wasOn() && !second.running());
    });
    std::ofstream(file) << "{\"test\": {\"port\": \"x\", \"code\": 7}}";
    t.Ui([&] {
        Remote third(t.app, options);
        Check("a damaged file: a new code", third.code().size() == 9 && third.code() != code);
    });
}

// The app's handlers for a browser's page end what they are called through.
void CheckInside(Tested& t) {
    RemoteOptions options;
    options.address = "127.0.0.1";
    options.allow = {"inside"};
    std::unique_ptr<Remote> remote = t.Ui([&] { return std::make_unique<Remote>(t.app, options); });
    t.Start(*remote);
    // Whether a page connected, its call ran fn and its window went.
    const auto inside = [&](const std::function<void()>& fn) {
        bool ran = false;
        t.Ui([&] {
            t.inside = [&ran, fn] {
                ran = true;
                fn();
            };
        });
        Client client(remote->port());
        client.Enter(remote->code());
        if (!client.Open()) return false;
        client.Call("inside", json::array());
        return WaitFor([&] { return t.Ui([&] { return ran && t.app.windows().empty(); }); });
    };
    Check("a browser's call closes its window", inside([&] { t.app.sender()->close(); }));
    Check("one makes a new code", inside([&] { remote->newCode(); }) && remote->browsers().empty());
    Check("one moves the port", inside([&] {
        for (int i = 0; i < 20; ++i) {
            try {
                return remote->setPort(AnyPort());
            } catch (const std::runtime_error&) {}
        }
    }) && remote->running());
    Check("one stops the remote", inside([&] { remote->stop(); }) && !remote->running());
    t.Ui([&] { remote->start(); });
    Check("one destroys it", inside([&] { remote.reset(); }) && !remote);
    // And onBrowser, before the page is there.
    t.Ui([&] {
        remote = std::make_unique<Remote>(t.app, options);
        remote->onBrowser = [&](Window&) { remote.reset(); };
    });
    t.Start(*remote);
    Client third(remote->port());
    third.Enter(remote->code());
    Check("onBrowser destroys it", !third.Open() && t.Ui([&] { return !remote && t.app.windows().empty(); }));
}

void CheckC(Tested& t, uniapi_app* app) {
    t.Ui([&] {
        uniapi_remote_options options;
        uniapi_remote_options_init(&options);
        Check("C: the defaults", options.port == 8330 && options.max_browsers == 8 && !options.allow);
        const char* allow[] = {"add"};
        options.allow = allow;
        options.allow_count = 1;
        options.address = "127.0.0.1";
        options.port = AnyPort();
        uniapi_remote* remote = uniapi_remote_new(app, &options);
        int ok = uniapi_remote_start(remote);
        for (int i = 0; i < 20 && !ok; ++i) ok = uniapi_remote_set_port(remote, AnyPort()) && uniapi_remote_start(remote);
        Check("C: started", ok && uniapi_remote_running(remote));
        char* code = uniapi_remote_code(remote);
        char* link = uniapi_remote_link(remote);
        char* qr = uniapi_remote_qr(remote);
        char** urls = uniapi_remote_urls(remote);
        Check("C: the code, link and QR code", code && link && qr && urls && urls[0] && Has(link, urls[0]) &&
              Has(link, std::string(code).substr(0, 4)) && Has(qr, "<svg"));
        uniapi_free(code);
        uniapi_free(link);
        uniapi_free(qr);
        uniapi_free_list(urls);
        Check("C: nobody there", uniapi_remote_browsers(remote, nullptr, 0) == 0);
        Check("C: no port", !uniapi_remote_set_port(remote, 70000) && Has(uniapi_last_error(), "70000"));
        Check("C: a window of this desktop", !uniapi_window_remote(uniapi_main_window(app)));
        uniapi_remote_stop(remote);
        Check("C: stopped", !uniapi_remote_running(remote));
        uniapi_remote_free(remote);
        options.allow_count = 1;
        allow[0] = "a*b";
        Check("C: a '*' in the middle", !uniapi_remote_new(app, &options) && Has(uniapi_last_error(), "end only"));
        Check("a text too long for a QR code", !uniapi_qr_svg(std::string(214, 'x').c_str()));
    });
}

// --- A real browser -------------------------------------------------------------------------------

#ifndef _WIN32
// In a process group of its own (a browser is several processes), ended with Stop.
pid_t StartBrowser(const std::string& program, const fs::path& profile, const std::string& link) {
    std::vector<std::string> command = {program};
    if (Has(program, "firefox")) {
        for (const char* option : {"--headless", "--no-remote", "--profile"}) command.push_back(option);
        command.push_back(profile.string());
    } else {
        for (const char* option : {"--headless=new", "--no-first-run", "--disable-gpu", "--no-default-browser-check",
                                   "--password-store=basic", "--use-mock-keychain"}) command.push_back(option);
        command.push_back("--user-data-dir=" + profile.string());
    }
    command.push_back(link);
    std::vector<char*> arguments;
    for (std::string& argument : command) arguments.push_back(argument.data());
    arguments.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        setpgid(0, 0);
        if (!std::freopen("/dev/null", "w", stderr) || !std::freopen("/dev/null", "w", stdout)) _exit(126);
        execvp(arguments[0], arguments.data());
        _exit(127);
    }
    return child;
}
void StopBrowser(pid_t child) {
    if (child <= 0) return;
    kill(-child, SIGTERM);
    for (int i = 0; i < 50 && waitpid(child, nullptr, WNOHANG) == 0; ++i) std::this_thread::sleep_for(100ms);
    kill(-child, SIGKILL);
    waitpid(child, nullptr, WNOHANG);
}
#endif

void CheckBrowser(Tested& t, Remote& remote, const std::string& program, const fs::path& scratch) {
    const std::string link = t.Ui([&] { return remote.link(); });
    const auto patience = program.empty() ? std::chrono::milliseconds(600s) : std::chrono::milliseconds(60s);
#ifndef _WIN32
    pid_t browser = 0;
    if (!program.empty()) {
        fs::create_directories(scratch / "profile");
        browser = StartBrowser(program, scratch / "profile", link);
    }
#else
    (void)scratch;
#endif
    if (program.empty()) {
        std::printf("Open in a browser: %s\n(code %s)\n", link.c_str(), t.Ui([&] { return remote.code(); }).c_str());
        std::fflush(stdout);
    }
    // Frames and an event for it, until it has reported.
    int n = 0;
    const bool reported = WaitFor([&] {
        t.Ui([&] {
            for (const auto& there : remote.browsers()) there.window->emit("hello", {{"text", "hi"}});
            uniapi::Stream::Slot slot;
            if (t.meter.acquire(slot)) {
                std::fill(slot.data, slot.data + 64, uint8_t(++n));
                t.meter.publish(slot, 64, n);
            }
        });
        std::this_thread::sleep_for(20ms);
        std::lock_guard<std::mutex> lock(t.mutex);
        return !t.reports.empty();
    }, patience);
    if (Check("the browser's page reported", reported)) {
        const json report = [&] {
            std::lock_guard<std::mutex> lock(t.mutex);
            return t.reports[0];
        }();
        for (const json& check : report) Check("browser: " + check.value("name", ""), check.value("ok", false), check.value("detail", ""));
        Check("browser: what it put into the sink", [&] {
            std::lock_guard<std::mutex> lock(t.mutex);
            return t.put == std::vector<size_t>{1000};
        }());
        Check("a call to it, with binary data", [&] {
            auto result = std::make_shared<std::promise<json>>();
            t.Ui([&] { remote.browsers()[0].window->call("size", {Bytes(std::vector<uint8_t>(5000, 1))}, [result](uniapi::Result r) { result->set_value(r.ok ? r.value : json(r.error)); }); });
            return result->get_future().get() == 5000;
        }());
        // The app goes and comes back: the page says so, and is there again by itself.
        t.Ui([&] { remote.stop(); });
        std::this_thread::sleep_for(1s);
        t.Ui([&] { remote.start(); });
        const bool back = WaitFor([&] {
            std::lock_guard<std::mutex> lock(t.mutex);
            return !t.returns.empty();
        }, patience);
        if (Check("the page is back by itself", back)) {
            std::lock_guard<std::mutex> lock(t.mutex);
            const json& lost = t.returns[0];
            Check("uniapi-lost", lost.value("reason", "") == "connection", lost.dump());
            Check("a call waiting then is rejected", Has(lost.value("hanging", ""), "lost"), lost.dump());
            Check("one made after it too", Has(lost.value("later", ""), "lost"), lost.dump());
            Check("the page says it", Has(lost.value("cover", ""), "No connection"), lost.dump());
        }
        // Then it finds its connection dead, as a phone that was locked: back within seconds.
        const bool again = WaitFor([&] {
            std::lock_guard<std::mutex> lock(t.mutex);
            return t.returns.size() > 1;
        }, patience);
        if (Check("a page that slept is back by itself", again)) {
            std::lock_guard<std::mutex> lock(t.mutex);
            const json& slept = t.returns[1];
            Check("it noticed within 4 s", slept.value("noticed", 99999.0) < 4000, slept.dump());
            Check("and was back within 6 s", slept.value("took", 99999.0) < 6000, slept.dump());
            std::printf("        (noticed after %.0f ms, back after %.0f ms)\n", slept.value("noticed", 0.0), slept.value("took", 0.0));
        }
    }
#ifndef _WIN32
    StopBrowser(browser);
#endif
}

}  // namespace

int main(int argc, char** argv) {
    std::string browser;
    bool serve = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--serve") serve = true;
        if (argument == "--browser" && i + 1 < argc) browser = argv[++i];
    }
#ifdef _WIN32
    if (!browser.empty()) {
        std::printf("--browser isn't done on Windows: use --serve\n");
        return 3;
    }
#endif
    // A config folder of the test's own.
    const fs::path scratch = fs::temp_directory_path() / ("uniapi-remote-test-" + std::to_string(AnyPort()) + std::to_string(AnyPort()));
    fs::create_directories(scratch);
#ifdef _WIN32
    _putenv_s("APPDATA", scratch.string().c_str());
#elif defined(__APPLE__)
    const char* const home = std::getenv("HOME");
    const std::string realHome = home ? home : "";
    setenv("HOME", scratch.c_str(), 1);
#else
    setenv("XDG_CONFIG_HOME", scratch.c_str(), 1);
#endif

    {
        uniapi::AppOptions options;
        options.title = "uniapi remote test";
        options.activate = false;
        uniapi_app handle(options);  // the App in C's hands, for both APIs
        uniapi::App& app = handle.app;
        app.serve(remote_test_web);
        Tested t{app, app.stream("meter", 64, 2), {}, {}, {}, {}, {}, {}, {}, {}};
        app.expose("add", [](int a, int b) { return a + b; });
        app.expose("echo", [](Bytes bytes) { return bytes; });
        app.expose("secret", [] { return 1; });
        app.expose("inside", [&] {
            const auto fn = t.inside;  // a copy: it ends itself
            if (fn) fn();
        });
        app.expose("who", [&] { return std::string(app.sender() && app.sender()->remote() ? "remote" : "own"); });
        app.expose("volume", [&] { return t.volume; });
        app.expose("setVolume", [&](double value) {
            t.volume = value;
            if (app.sender() != &app) app.emit("volume", value);
            for (Window* window : app.windows()) {
                if (window != app.sender()) window->emit("volume", value);
            }
        });
        app.exposeHandler("never", [&](const json&, uniapi::Reply reply) { t.never.push_back(std::move(reply)); });
        app.on("loud", [&](const json&) { t.Log("loud"); });
        app.on("quiet", [&](const json&) { t.Log("quiet"); });
        app.on("report", [&](const json& data) {
            std::lock_guard<std::mutex> lock(t.mutex);
            t.reports.push_back(data);
        });
        app.on("back", [&](const json& data) {
            std::lock_guard<std::mutex> lock(t.mutex);
            t.returns.push_back(data);
        });

        RemoteOptions o;
        o.port = AnyPort();
        o.name = "Mixer <1>";
        o.hint = "In the app: Options & Remote";
        o.page = "/browser.html";
        o.allow = {"add", "echo", "who", "never", "loud", "report", "back", "pixels"};
        o.maxBrowsers = 2;
        if (!serve) o.address = "127.0.0.1";
        Remote remote(app, o);
        t.Watch(remote);

        std::thread test;
        std::unique_ptr<Client> last;
        app.onConnect = [&](const std::string&) {
            app.onConnect = nullptr;
            test = std::thread([&] {
                try {
                    Check("off until start()", !t.Ui([&] { return remote.running(); }));
                    t.Start(remote);
                    if (serve || !browser.empty()) {
                        CheckBrowser(t, remote, browser, scratch);
                    } else {
                        CheckServer(t, remote);
                        CheckPage(t, remote);
                        CheckEnds(t, remote);
                        CheckPhones(t);
                        CheckKept(t, scratch);
                        CheckInside(t);
                        CheckC(t, &handle);
                        // The App ends with a page connected.
                        last = std::make_unique<Client>(remote.port());
                        last->Enter(t.Ui([&] { return remote.code(); }));
                        Check("a page as the app ends", last->Open());
                    }
                } catch (const std::exception& e) {
                    Check("the test ran through", false, e.what());
                }
                app.quit();
            });
        };
        app.navigate("/index.html");
        app.run();
        if (test.joinable()) test.join();
        last.reset();
    }
    std::error_code error;
    fs::remove_all(scratch, error);
    std::printf("%d passed, %d failed\n", passed.load(), failed.load());
    return failed || !passed ? 1 : 0;
}
