// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The strict calls test: AppOptions::strictCalls. The page calls C++'s exposed functions with the
// two mistakes nlohmann's decoding lets through (an extra argument, an object field the type
// hasn't), and with ones that fail either way (too few arguments, a wrong type). Strict, the two
// mistakes reject the call, saying which; --loose (the default options) they are let through, as
// before. Binary data, maps and plain JSON arguments are never refused. A number out of range of
// the integer it is for rejects the call either way, wherever it is in the argument. Exits with 0
// when every check passes.
//
//   uniapi_strict_test [--loose] [--exit]

#include <uniapi/uniapi.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

UNIAPI_ASSETS(strict_web);

struct Settings {
    int volume = 0;
    std::string name;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, volume, name)

struct Mixer {
    Settings main;
    std::vector<Settings> channels;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Mixer, main, channels)

struct Tagged {
    uniapi::Bytes data;
    std::string label;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Tagged, data, label)

// Limits what comes to 0 to 100 itself.
struct Percent {
    int value = 0;
};
void to_json(uniapi::json& j, const Percent& p) { j = p.value; }
void from_json(const uniapi::json& j, Percent& p) { p.value = int(std::clamp(j.get<double>(), 0.0, 100.0)); }

struct Numbers {
    std::vector<Percent> percents;
    uint8_t level = 0;
    uint32_t id = 0;
    int64_t time = 0;
    double exact = 0;
    std::set<int> set;
    std::map<int, int> map;
    Percent percent;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Numbers, percents, level, id, time, exact, set, map, percent)

int main() {
    bool strict = true;
    bool keepOpen = true;
    for (const std::string& argument : uniapi::arguments()) {
        if (argument == "--loose") {
            strict = false;
        } else if (argument == "--exit") {
            keepOpen = false;
        } else {
            std::printf("unknown option %s\nusage: uniapi_strict_test [--loose] [--exit]\n", argument.c_str());
            return 2;
        }
    }
    uniapi::AppOptions options;
    options.title = strict ? "uniapi strict calls test" : "uniapi strict calls test (loose)";
    options.width = 520;
    options.height = 360;
    options.activate = keepOpen;
    options.startHidden = !keepOpen;
    options.strictCalls = strict;
    uniapi::App app(options);
    app.serve(strict_web);

    app.expose("add", [](int a, int b) { return a + b; });
    app.expose("set", [](Settings s) { return s.volume; });
    app.expose("setMixer", [](const Mixer& m) { return int(m.channels.size()); });
    app.expose("count", [](std::map<std::string, int> m) { return int(m.size()); });
    app.expose("keys", [](const uniapi::json& any) { return int(any.size()); });
    app.expose("list", [](std::vector<int> v) { return int(v.size()); });
    app.expose("bytesOfList", [](std::map<std::string, std::vector<uint8_t>> m) { return int(m.size()); });
    app.expose("pair", [](std::pair<int8_t, std::string> p) { return int(p.first); });
    app.expose("numbers", [](Numbers n) { return n; });
    app.expose("withBytes", [](Tagged t) { return int(t.data.size()); });

    int passed = 0, failed = 0;
    std::string lines;
    auto check = [&](const std::string& name, bool ok, const std::string& detail) {
        ok ? ++passed : ++failed;
        const std::string line = std::string(ok ? "  pass  " : "  FAIL  ") + name + (ok ? "" : ": " + detail);
        std::printf("%s\n", line.c_str());
        lines += line + "\n";
    };
    auto value = [](const uniapi::json& r) { return r.contains("value") ? r["value"] : uniapi::json(); };
    auto error = [](const uniapi::json& r) { return r.value("error", std::string()); };

    bool started = false;
    app.onConnect = [&](const std::string&) {
        if (started) return;
        started = true;
        app.call("run", uniapi::json::array(), [&](const uniapi::Result& result) {
            const uniapi::json r = result.ok ? result.value : uniapi::json::object();
            const std::string mode = strict ? "strict: " : "loose: ";
            if (strict) {
                check(mode + "an extra argument rejects the call, saying how many came", error(r["extra"]) == "expected 2 argument(s), got 3",
                      r["extra"].dump());
                check(mode + "a misspelled field rejects the call, naming it", error(r["misspelt"]) == "argument 1: unknown field \"volum\"",
                      r["misspelt"].dump());
                check(mode + "a misspelled field deeper down too (in a list of objects)",
                      error(r["nested"]) == "argument 1: unknown field \"channels[0].pan\"", r["nested"].dump());
            } else {
                check(mode + "an extra argument is ignored", value(r["extra"]) == 3, r["extra"].dump());
                check(mode + "a misspelled field is ignored (the field keeps its default)", value(r["misspelt"]) == 0, r["misspelt"].dump());
                check(mode + "a misspelled field deeper down is ignored", value(r["nested"]) == 1, r["nested"].dump());
            }
            check(mode + "too few arguments reject the call, saying how many came", error(r["few"]) == "expected 2 argument(s), got 1",
                  r["few"].dump());
            check(mode + "a wrong type rejects the call, naming the argument",
                  error(r["wrongType"]).rfind("argument 1: ", 0) == 0 && error(r["wrongType"]).find("type must be number") != std::string::npos,
                  r["wrongType"].dump());
            check(mode + "a right call answers", value(r["exact"]) == 3 && value(r["spelt"]) == 3,
                  r["exact"].dump() + " " + r["spelt"].dump());
            check(mode + "maps, plain JSON and binary data are taken as they come",
                  value(r["map"]) == 3 && value(r["json"]) == 2 && value(r["bytes"]) == 3,
                  r["map"].dump() + " " + r["json"].dump() + " " + r["bytes"].dump());
            auto refused = [&](const char* what, const char* number, const char* where) {
                check(mode + "a number out of range rejects the call: " + what,
                      error(r[what]) == "argument 1: the number " + std::string(number) + " in \"" + where + "\" is out of the parameter's range",
                      r[what].dump());
            };
            refused("bigInList", "2147483648", "[1]");
            refused("hugeInList", "1e+300", "[0]");
            refused("bigInMap", "256", "b[2]");
            refused("bigInPair", "200", "[0]");
            refused("bigInObject", "300", "level");
            refused("negativeInObject", "-1", "id");
            refused("hugeInObject", "1e+300", "time");
            refused("bigInSet", "4294967296", "set[1]");
            refused("bigAlone", "4294967297", "set[1]");
            refused("bigKey", "4294967296", "map[1][0]");
            refused("bigUnderKey", "4294967296", "map[0][1]");
            refused("bigDeeper", "3000000000", "channels[1].volume");
            check(mode + "numbers in range pass: the ends, fractions, sets and maps in another order, a limit of the type's own",
                  value(r["fits"]) == uniapi::json::parse(R"({"percents":[0,44,100],"level":255,"id":4294967295,"time":-9007199254740991,"exact":1e300,)"
                                                         R"("set":[44,300],"map":[[44,2],[300,1]],"percent":100})"),
                  r["fits"].dump());
            std::printf("\nstrict calls (%s): %d passed, %d failed\n", strict ? "strict" : "loose", passed, failed);
            if (!keepOpen) {
                app.quit();
                return;
            }
            app.call("show", uniapi::json::array({lines}));
        });
    };
    int ticks = 0;
    app.every(std::chrono::seconds(30), [&] {
        if (ticks++ == 0 || keepOpen) return;
        ++failed;
        std::printf("the test didn't finish within 30 s\n");
        app.quit();
    });
    app.navigate("/index.html");
    app.run();
    return failed == 0 && started ? 0 : 1;
}
