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

// Undoes what Install did, or a part of it; may be interrupted and run again. A file is only ever
// replaced by a rename, so there is always one.
void Undo(const fs::path& folder, const State& state, const Step& step) {
    for (const State::File& file : state.files) {
        const fs::path target = Named(state.root, file.name), old = Named(folder / "old", file.name);
        std::error_code error;
        if (file.existed) {
            if (!fs::exists(old, error)) continue;  // not replaced yet, or back already
            if (step) step();
            if (SameFile(old, target)) {
                fs::remove(old);  // kept, but not replaced yet
            } else {
                fs::rename(old, target);
                Flush(target.parent_path());
            }
        } else if (!fs::exists(Named(folder / "new", file.name), error)) {
            if (step) step();
            fs::remove(target, error);  // the release's own
        }
    }
}

}  // namespace

fs::path UpdateFolder(const fs::path& program) { return program.parent_path() / ("." + program.filename().string() + ".update"); }

fs::path RootOf(const fs::path& program, const std::string& name) {
    fs::path root = program.parent_path();
    for (auto depth = std::count(name.begin(), name.end(), '/'); depth > 0; --depth) root = root.parent_path();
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
                                 {"program", state.program}, {"files", files}, {"starts", state.starts}, {"why", why}};
    const fs::path fresh = folder / "state.json.new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << json.dump(1);
        out.close();
        if (!out) throw std::runtime_error("can't write " + fresh.string() + " (disk full?)");
    }
    Flush(fresh);
    fs::rename(fresh, folder / "state.json");
    Flush(folder);
}

State Plan(const fs::path& folder, const fs::path& program, const std::vector<std::string>& files, const std::string& from,
           const std::string& to) {
    const std::string name = program.filename().u8string();
    const std::string* found = nullptr;
    for (const std::string& file : files) {
        if (file.substr(file.rfind('/') + 1) != name) continue;  // (npos + 1: 0, the whole name)
        // The nearest to the top, if there are several ("mixer" and "extras/mixer").
        if (!found || std::count(file.begin(), file.end(), '/') < std::count(found->begin(), found->end(), '/')) found = &file;
    }
    if (!found) throw std::runtime_error("the release holds no program named \"" + name + "\"");
    // "bin/mixer" is <root>/bin/mixer: the program must lie in a "bin" here as well.
    fs::path root = program.parent_path();
    for (fs::path part = fs::u8path(*found).parent_path(); !part.empty(); part = part.parent_path()) {
        if (root.filename() != part.filename()) {
            throw std::runtime_error("the app is installed in another way than the release is made (\"" + *found + "\"), here " + program.string());
        }
        root = root.parent_path();
    }
    State state;
    state.state = "ready";
    state.from = from;
    state.to = to;
    state.root = root.string();
    state.program = *found;
    for (const std::string& file : files) {
        const fs::path target = Named(root, file);
        const fs::file_status status = fs::symlink_status(target);
        const bool exists = status.type() != fs::file_type::not_found;
        if (exists && fs::is_directory(status)) throw std::runtime_error("there is a folder where the release has a file: " + target.string());
        fs::path parent = target.parent_path();
        while (!fs::exists(parent) && parent != parent.parent_path()) parent = parent.parent_path();
        if (!fs::is_directory(parent) || !Writable(parent)) throw std::runtime_error("can't write in " + parent.string());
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
        for (State::File& file : state.files) {  // as it is now: Plan was a while ago
            std::error_code error;
            file.existed = fs::symlink_status(Named(state.root, file.name), error).type() != fs::file_type::not_found;
        }
        change();
        state.state = "installing";
        WriteState(folder, state);
        for (const State::File& file : state.files) {
            if (!file.existed) continue;
            const fs::path old = Named(folder / "old", file.name);
            change();
            fs::create_directories(old.parent_path());
            KeepCopy(Named(state.root, file.name), old);
            Flush(old.parent_path());
        }
        for (const State::File& file : state.files) {
            const fs::path target = Named(state.root, file.name);
            change();
            fs::create_directories(target.parent_path());
            fs::rename(Named(folder / "new", file.name), target);
            Flush(target.parent_path());
        }
        change();
        state.state = "installed";
        state.starts = 0;
        WriteState(folder, state);
        return true;
    } catch (const std::exception& e) {
        const std::string why = e.what();
        std::error_code error;
        // The program in place, only the note about it failed: that is an installed release, and
        // the next start finds it so ("installing", nothing left in new/).
        if (!fs::exists(Named(folder / "new", state.program), error)) return true;
        Undo(folder, state, step);
        state.state = "failed";
        state.why = why;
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
        std::error_code error;
        const bool swapped = !fs::exists(Named(folder / "new", state.program), error);
        if (!swapped) Undo(folder, state, step);
        if (step) step();
        state.state = swapped ? "installed" : "failed";
        state.why = swapped ? "" : "the program ended while it was being installed";
        state.starts = 0;
        WriteState(folder, state);
    }
}

}  // namespace uniapi::updater
