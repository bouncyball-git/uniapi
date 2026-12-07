// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

#pragma once

// For the tests (latency, selftest): on Windows, the web engine's browser process (WebView2's: the
// msedgewebview2.exe this program started), its private memory every 10 ms on a thread of its
// own: Mark() starts over, Peak() is the highest since, in MiB. Elsewhere there is nothing to
// read: Mark() and Peak() give -1.

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <thread>

class BrowserMemory {
public:
    BrowserMemory() : thread_([this] { Run(); }) {}
    ~BrowserMemory() {
        stop_ = true;
        thread_.join();
    }
    double Mark() {
        peak_ = current_.load();
        return double(current_.load()) / 1048576.0;
    }
    double Peak() const { return double(peak_.load()) / 1048576.0; }

private:
    void Run() {
        HANDLE process = nullptr;
        while (!stop_) {
            if (!process) process = Find();
            PROCESS_MEMORY_COUNTERS_EX counters{};
            if (process && GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                                sizeof counters)) {
                const uint64_t now = counters.PrivateUsage;
                current_ = now;
                uint64_t peak = peak_;
                while (now > peak && !peak_.compare_exchange_weak(peak, now)) {
                }
            } else if (process) {
                CloseHandle(process);
                process = nullptr;
            }
            Sleep(10);
        }
        if (process) CloseHandle(process);
    }
    static HANDLE Find() {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof entry;
        HANDLE found = nullptr;
        for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
            if (entry.th32ParentProcessID == GetCurrentProcessId() && _wcsicmp(entry.szExeFile, L"msedgewebview2.exe") == 0)
                found = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, entry.th32ProcessID);
        }
        CloseHandle(snapshot);
        return found;
    }
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> current_{0};
    std::atomic<uint64_t> peak_{0};
    std::thread thread_;
};
#else
class BrowserMemory {
public:
    double Mark() { return -1; }
    double Peak() const { return -1; }
};
#endif
