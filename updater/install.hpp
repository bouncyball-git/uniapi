// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// Puts a release's files in place of the installed ones, so that whatever happens on the way (an
// error, the program killed, the power gone) the program is there, whole, in the old version or
// the new one. No App in here: tested on its own.
//
// Everything happens in one folder beside the program (macOS: beside the .app, ".<name>.app.update"),
// ".<program>.update":
//   download.zip, new/ (the release unpacked), old/ (the files it replaces), state.json
//
//   ready       new/ is complete
//   installing  old/ is being filled, then new/'s files go into place, the program itself last.
//               Found at a start: the program in place already, it is finished; else undone
//   installed   until the new version's page has connected. `starts` counts its starts till then
//   restoring   the old files are going back
//   restored    done: `to` is the version that didn't come up
//   failed      installing went wrong and was undone; `why`
//   done        the new version came up: the folder is to be removed
//
// A macOS app is a folder with a signature over all of it (<name>.app): the whole of it changes
// places with the new one, in one step. The old one is then in new/, and old/ isn't used.
//
// On Windows a program that runs can't be overwritten, only moved: for the moment between two
// renames there is none under its name (disk.hpp, Replace).

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace uniapi::updater {

struct State {
    std::string state;
    std::string from, to;  // versions
    std::string root;      // the folder the files' names start from; a bundle's: the installed .app
    std::string program;   // the program's name in the release ("bin/mixer")
    struct File {
        std::string name;
        bool existed = false;  // there is an old one (in old/)
    };
    std::vector<File> files;  // the program last; none for a bundle
    std::string bundle;       // macOS: the .app's name in the release ("Mixer.app")
    std::string id;           // a bundle's: the new program's (FileId), which says where it is
    int starts = 0;
    std::string why;
};

std::filesystem::path UpdateFolder(const std::filesystem::path& program);
std::filesystem::path BundleOf(const std::filesystem::path& program);  // the .app it is in, or empty
// State::root for the program as it lies now.
std::filesystem::path RootOf(const std::filesystem::path& program, const State& state);
// Whether the program's place can be written to, and so replaced.
bool Replaceable(const std::filesystem::path& program);
bool ReadState(const std::filesystem::path& folder, State& state);  // false: none, or not readable
void WriteState(const std::filesystem::path& folder, const State& state);

// The state for installing `files` (unpacked in folder/new) over the running program: finds the
// program among them by its name, which says where the others go. Throws if it isn't there, lies
// elsewhere than in the installed app, or a file couldn't be put in its place.
State Plan(const std::filesystem::path& folder, const std::filesystem::path& program, const std::vector<std::string>& files,
           const std::string& from, const std::string& to);

// `step` is called before each change on the disk (the tests end the process there).
using Step = std::function<void()>;
bool Install(const std::filesystem::path& folder, State& state, const Step& step = {});  // false: undone, state "failed"
void Restore(const std::filesystem::path& folder, State& state, const Step& step = {});  // the old files back: "restored"
// What a start finds: "installing" and "restoring" are brought to an end. Gives the state after.
void Recover(const std::filesystem::path& folder, State& state, const Step& step = {});

}  // namespace uniapi::updater
