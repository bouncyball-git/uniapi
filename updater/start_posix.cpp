// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The start of the new version once this one has ended (Linux and macOS).

#include "native.hpp"

#ifdef __APPLE__
#include "install.hpp"

#include <crt_externs.h>
#include <spawn.h>
#include <sys/wait.h>
#endif
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <fstream>
#include <iterator>

namespace uniapi::updater {

namespace {

// The program's arguments, itself first, and the environment it was started with.
#ifdef __APPLE__
std::vector<std::string> List(char** texts) {
    std::vector<std::string> list;
    for (; texts && *texts; ++texts) list.emplace_back(*texts);
    return list;
}
std::vector<std::string> Arguments() { return List(*_NSGetArgv()); }
std::vector<std::string> Environment() { return List(*_NSGetEnviron()); }
#else
std::vector<std::string> Lines(const char* file) {  // of a /proc file: each ends with a NUL
    std::ifstream in(file, std::ios::binary);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> lines;
    for (size_t start = 0; start < all.size();) {
        const size_t end = std::min(all.find('\0', start), all.size());
        lines.push_back(all.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}
std::vector<std::string> Arguments() { return Lines("/proc/self/cmdline"); }
// As this process found it: uniapi changes some of it for GTK and WebKit as it starts.
std::vector<std::string> Environment() { return Lines("/proc/self/environ"); }
#endif

}  // namespace

bool StartAfterExit(const std::string& program) {
    std::vector<std::string> arguments = Arguments(), environment = Environment();
    if (arguments.empty()) arguments.push_back(program);
    std::vector<char*> argv, envp;
    for (std::string& text : arguments) argv.push_back(text.data());
    for (std::string& text : environment) envp.push_back(text.data());
    argv.push_back(nullptr);
    envp.push_back(nullptr);
#ifdef __APPLE__
    // An .app the system started is started by the system again. As a child of this process it
    // would answer to macOS as a part of it, and this one's file is gone after an update: what
    // needs the person's leave (their folders, the camera) was refused without asking them.
    const std::string bundle = getppid() == 1 ? BundleOf(std::filesystem::u8path(program)).u8string() : "";
    std::vector<std::string> opening = {"/usr/bin/open", "-n", bundle, "--args"};  // it hands on its environment
    opening.insert(opening.end(), arguments.begin() + 1, arguments.end());
    std::vector<char*> openArgv;
    for (std::string& text : opening) openArgv.push_back(text.data());
    openArgv.push_back(nullptr);
#endif
    // A child that waits for the end of a pipe only this process holds open, then becomes the
    // program. Between fork and execve only what is allowed there (threads are running here).
    int ends[2];
#ifdef __APPLE__
    if (pipe(ends) != 0) return false;
    for (int end : ends) fcntl(end, F_SETFD, FD_CLOEXEC);
#else
    if (pipe2(ends, O_CLOEXEC) != 0) return false;
#endif
    rlimit limit{};
    const int most = getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < 65536 ? int(limit.rlim_cur) : 65536;
    const char* path = program.c_str();
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
        setsid();
        // Everything else this process has open (the display, the web processes' sockets) must
        // close when it ends, not when the new version does.
        for (int fd = 3; fd < most; ++fd) {
            if (fd != ends[0]) close(fd);
        }
        char byte;
        while (read(ends[0], &byte, 1) < 0 && errno == EINTR) {
        }
        // Its files close one after the other as it ends (one of them the single instance's): it
        // is over once this process has another parent.
        const timespec moment{0, 1000000};
        while (getppid() == parent) nanosleep(&moment, nullptr);
#ifdef __APPLE__
        pid_t opener;
        int status = 0;
        if (!bundle.empty() && posix_spawn(&opener, openArgv[0], nullptr, nullptr, openArgv.data(), envp.data()) == 0) {
            while (waitpid(opener, &status, 0) < 0 && errno == EINTR) {
            }
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) _exit(0);
        }  // it couldn't: started from here then
#endif
        execve(path, argv.data(), envp.data());
        _exit(127);
    }
    close(ends[0]);
    if (child < 0) close(ends[1]);
    return child > 0;  // ends[1] stays open until this process ends
}

}  // namespace uniapi::updater
