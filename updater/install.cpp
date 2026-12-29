// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#include "install.hpp"

#include "disk.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace uniapi::updater {

namespace fs = std::filesystem;

namespace {

fs::path Named(const fs::path& folder, const std::string& name) { return folder / fs::u8path(name); }
fs::path Root(const State& state) { return fs::u8path(state.root); }

// Whether two names are one file's: on Windows whatever the case.
bool SameName(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    std::wstring x = a.native(), y = b.native();
    for (std::wstring* text : {&x, &y}) {
        for (wchar_t& c : *text) c = c >= L'A' && c <= L'Z' ? wchar_t(c + 32) : c;
    }
    return x == y;
#else
    return a == b;
#endif
}

// The new program is in its place.
bool Swapped(const fs::path& folder, const State& state) {
    if (!state.bundle.empty()) return !state.id.empty() && FileId(Named(Root(state), state.program.substr(state.bundle.size() + 1))) == state.id;
    std::error_code error;
    return !fs::exists(Named(folder / "new", state.program), error);
}

// Undoes what Install did, or a part of it; may be interrupted and run again. A file is only ever
// replaced by a rename, so there is always one.
void Undo(const fs::path& folder, const State& state, const Step& step) {
    if (!state.bundle.empty()) {
        if (!Swapped(folder, state)) return;
        if (step) step();
        Exchange(Named(folder / "new", state.bundle), Root(state));
        Flush(Root(state).parent_path());
        return;
    }
    for (const State::File& file : state.files) {
        const fs::path target = Named(Root(state), file.name), old = Named(folder / "old", file.name);
        std::error_code error;
        if (file.existed) {
            if (!fs::exists(old, error)) continue;  // not replaced yet, or back already
            if (step) step();
            if (SameFile(old, target)) {
                fs::remove(old, error);  // kept, but not replaced yet
            } else {
                Replace(old, target, folder / "trash");
                Flush(target.parent_path());
            }
        } else if (!fs::exists(Named(folder / "new", file.name), error)) {
            if (step) step();
            fs::remove(target, error);  // the release's own
        }
    }
}

}  // namespace

fs::path BundleOf(const fs::path& program) {
    const fs::path macos = program.parent_path(), contents = macos.parent_path(), bundle = contents.parent_path();
    return macos.filename() == "MacOS" && contents.filename() == "Contents" && bundle.extension() == ".app" ? bundle : fs::path();
}

fs::path UpdateFolder(const fs::path& program) {
    const fs::path bundle = BundleOf(program), unit = bundle.empty() ? program : bundle;
    return unit.parent_path() / fs::u8path("." + unit.filename().u8string() + ".update");
}

bool Replaceable(const fs::path& program) {
    const fs::path bundle = BundleOf(program);  // a folder that moves must be writable itself
    return Writable(UpdateFolder(program).parent_path()) && (bundle.empty() || Writable(bundle));
}

fs::path RootOf(const fs::path& program, const State& state) {
    if (!state.bundle.empty()) return BundleOf(program);
    fs::path root = program.parent_path();
    for (auto depth = std::count(state.program.begin(), state.program.end(), '/'); depth > 0; --depth) root = root.parent_path();
    return root;
}

bool ReadState(const fs::path& folder, State& state) {
    try {
        std::ifstream in(folder / "state.json", std::ios::binary);
        if (!in) return false;
        const nlohmann::json json = nlohmann::json::parse(in);
        State s;
        s.state = json.at("state").get<std::string>();
        s.from = json.at("from").get<std::string>();
        s.to = json.at("to").get<std::string>();
        s.root = json.at("root").get<std::string>();
        s.program = json.at("program").get<std::string>();
        s.starts = json.at("starts").get<int>();
        s.why = json.at("why").get<std::string>();
        s.bundle = json.value("bundle", "");
        s.id = json.value("id", "");
        for (const auto& file : json.at("files")) s.files.push_back({file.at("name").get<std::string>(), file.at("existed").get<bool>()});
        state = std::move(s);
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

void WriteState(const fs::path& folder, const State& state) {
    nlohmann::json files = nlohmann::json::array();
    for (const State::File& file : state.files) files.push_back({{"name", file.name}, {"existed", file.existed}});
    // An error's text may be in any encoding; a path that isn't UTF-8 can't be kept: dump throws.
    const auto why = nlohmann::json::parse(nlohmann::json(state.why).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    const nlohmann::json json = {{"state", state.state}, {"from", state.from}, {"to", state.to}, {"root", state.root},
                                 {"program", state.program}, {"files", files}, {"starts", state.starts}, {"why", why},
                                 {"bundle", state.bundle}, {"id", state.id}};
    const fs::path fresh = folder / "state.json.new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << json.dump(1);
        out.close();
        if (!out) throw std::runtime_error("can't write " + fresh.u8string() + " (disk full?)");
    }
    Flush(fresh);
    Replace(fresh, folder / "state.json", folder / "trash");
    Flush(folder);
}

State Plan(const fs::path& folder, const fs::path& program, const std::vector<std::string>& files, const std::string& from,
           const std::string& to) {
    const std::string name = program.filename().u8string();
    const std::string* found = nullptr;
    for (const std::string& file : files) {
        if (!SameName(fs::u8path(file.substr(file.rfind('/') + 1)), program.filename())) continue;  // (npos + 1: 0, the whole name)
        // The nearest to the top, if there are several ("mixer" and "extras/mixer").
        if (!found || std::count(file.begin(), file.end(), '/') < std::count(found->begin(), found->end(), '/')) found = &file;
    }
    if (!found) throw std::runtime_error("the release holds no program named \"" + name + "\"");
    const auto otherwise = [&] {
        return std::runtime_error("the app is installed in another way than the release is made (\"" + *found + "\"), here " + program.u8string());
    };
    State state;
    state.state = "ready";
    state.from = from;
    state.to = to;
    state.program = *found;
    const fs::path bundle = BundleOf(program), released = BundleOf(fs::u8path(*found));
    if (bundle.empty() != released.empty()) throw otherwise();
    if (!bundle.empty()) {
        // The person may have given the .app another name: it keeps it.
        state.bundle = released.u8string();
        state.root = bundle.u8string();
        for (const std::string& file : files) {
            if (file.rfind(state.bundle + "/", 0) != 0 || released.has_parent_path()) throw std::runtime_error("the release holds more than the .app: " + file);
        }
        if (!Replaceable(program)) throw std::runtime_error("can't replace " + state.root);
        WriteState(folder, state);
        return state;
    }
    // "bin/mixer" is <root>/bin/mixer: the program must lie in a "bin" here as well.
    fs::path root = program.parent_path();
    for (fs::path part = fs::u8path(*found).parent_path(); !part.empty(); part = part.parent_path()) {
        if (!SameName(root.filename(), part.filename())) throw otherwise();
        root = root.parent_path();
    }
    state.root = root.u8string();
    for (const std::string& file : files) {
        const fs::path target = Named(root, file);
        const fs::file_status status = fs::symlink_status(target);
        const bool exists = status.type() != fs::file_type::not_found;
        if (exists && fs::is_directory(status)) throw std::runtime_error("there is a folder where the release has a file: " + target.u8string());
        fs::path parent = target.parent_path();
        while (!fs::exists(parent) && parent != parent.parent_path()) parent = parent.parent_path();
        if (!fs::is_directory(parent) || !Writable(parent)) throw std::runtime_error("can't write in " + parent.u8string());
        if (file != *found) state.files.push_back({file, exists});
    }
    state.files.push_back({*found, true});
    WriteState(folder, state);
    return state;
}

bool Install(const fs::path& folder, State& state, const Step& step) {
    auto change = [&] {
        if (step) step();
    };
    try {
        if (!state.bundle.empty()) {
            state.id = FileId(Named(folder / "new", state.program));
            change();
            state.state = "installing";
            WriteState(folder, state);
            change();
            Exchange(Named(folder / "new", state.bundle), Root(state));
            Flush(Root(state).parent_path());
            change();
            state.state = "installed";
            state.starts = 0;
            WriteState(folder, state);
            return true;
        }
        for (State::File& file : state.files) {  // as it is now: Plan was a while ago
            std::error_code error;
            file.existed = fs::symlink_status(Named(Root(state), file.name), error).type() != fs::file_type::not_found;
        }
        change();
        state.state = "installing";
        WriteState(folder, state);
        for (const State::File& file : state.files) {
            if (!file.existed) continue;
            const fs::path old = Named(folder / "old", file.name);
            change();
            fs::create_directories(old.parent_path());
            KeepCopy(Named(Root(state), file.name), old);
            Flush(old.parent_path());
        }
        for (const State::File& file : state.files) {
            const fs::path target = Named(Root(state), file.name);
            change();
            fs::create_directories(target.parent_path());
            Replace(Named(folder / "new", file.name), target, folder / "trash");
            Flush(target.parent_path());
        }
        change();
        state.state = "installed";
        state.starts = 0;
        WriteState(folder, state);
        return true;
    } catch (const std::exception& e) {
        const std::string why = e.what();
        // The program in place, only the note about it failed: that is an installed release, and
        // the next start finds it so ("installing", and Swapped).
        if (Swapped(folder, state)) return true;
        state.state = "failed";
        state.why = why;
        try {
            Undo(folder, state, step);
        } catch (const std::exception& undo) {
            state.why += "; " + std::string(undo.what());
            return false;  // "installing" stays noted: undone at the next start
        }
        try {
            WriteState(folder, state);
        } catch (const std::exception&) {  // "installing" stays: undone again at the next start, nothing to do then
        }
        return false;
    }
}

void Restore(const fs::path& folder, State& state, const Step& step) {
    if (step) step();
    state.state = "restoring";
    WriteState(folder, state);
    Undo(folder, state, step);
    if (step) step();
    state.state = "restored";
    WriteState(folder, state);
}

void Recover(const fs::path& folder, State& state, const Step& step) {
    if (state.state == "restoring") {
        Restore(folder, state, step);
    } else if (state.state == "installing") {
        const bool swapped = Swapped(folder, state);
        if (!swapped) Undo(folder, state, step);
        if (step) step();
        state.state = swapped ? "installed" : "failed";
        state.why = swapped ? "" : "the program ended while it was being installed";
        state.starts = 0;
        WriteState(folder, state);
    }
}

}  // namespace uniapi::updater
