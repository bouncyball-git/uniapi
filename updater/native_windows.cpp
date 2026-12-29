// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater on Windows: downloads with WinHTTP, and the start of the new version.

#include "native.hpp"

#include "disk.hpp"

#include <uniapi/uniapi.hpp>

#include <windows.h>
#include <shlwapi.h>
#include <winhttp.h>

#include <cwchar>
#include <filesystem>
#include <mutex>
#include <utility>

namespace uniapi::updater {

namespace {

std::wstring Wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring wide(size_t(size), L'\0');
    if (size) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), size);
    return wide;
}

std::string Utf8(const wchar_t* text, size_t length) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, int(length), nullptr, 0, nullptr, nullptr);
    std::string utf8(size_t(size), '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, text, int(length), utf8.data(), size, nullptr, nullptr);
    return utf8;
}

// An error's text: WinHTTP's own (12000 and up) are in its library.
std::string Reason(DWORD error) {
    wchar_t* text = nullptr;
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                                      GetModuleHandleW(L"winhttp.dll"), error, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::string reason = size ? Utf8(text, size) : "";
    LocalFree(text);
    while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r' || reason.back() == ' ' || reason.back() == '.')) reason.pop_back();
    return (reason.empty() ? "the download failed" : reason) + " (" + std::to_string(error) + ")";
}

// Shared by the Fetch (UI thread) and WinHTTP's callback, which comes on threads of its own until
// HANDLE_CLOSING. What it has to say is posted to the UI thread, one thing at a time: the next
// piece is asked for once the last was taken.
struct Download : std::enable_shared_from_this<Download> {
    // For wanted and the handles; held while posting: no post once the Fetch is gone. Recursive:
    // WinHTTP may call back from within the call that asks it for something.
    std::recursive_mutex mutex;
    bool wanted = true;  // the Fetch is there
    Post post;
    FetchEvents events;  // UI thread
    std::wstring url;
    HINTERNET session = nullptr, connection = nullptr, request = nullptr;
    std::shared_ptr<Download> self;  // while the callback may come
    char buffer[64 * 1024];

    // Runs fn on the UI thread, if the Fetch is still there then.
    void Tell(std::function<void(Download&)> fn) {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (!wanted) return;
        post([download = shared_from_this(), fn = std::move(fn)] {
            if (download->Wanted()) fn(*download);
        });
    }
    bool Wanted() {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        return wanted;
    }
    // The last event. The handler may destroy the Fetch.
    void Finish(const std::string& error) {
        Tell([error](Download& d) {
            const auto done = std::move(d.events.done);
            d.Close();
            done(error);
        });
    }
    void Close() {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        wanted = false;
        for (HINTERNET* handle : {&request, &connection, &session}) {
            if (*handle) WinHttpCloseHandle(*handle);  // its last callback may come within this call
            *handle = nullptr;
        }
    }
    void Read() {
        std::unique_lock<std::recursive_mutex> lock(mutex);
        if (!request || WinHttpReadData(request, buffer, sizeof buffer, nullptr)) return;
        const DWORD error = GetLastError();
        lock.unlock();
        Finish(Reason(error));
    }
    bool Start();
    void Answered(HINTERNET handle);
};

// The answer's head is there. On WinHTTP's thread.
void Download::Answered(HINTERNET handle) {
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (status >= 300 && status < 400 && status != 304) {
        wchar_t location[4096], target[4096];
        size = sizeof location;
        DWORD length = 4096;
        if (!WinHttpQueryHeaders(handle, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &size, WINHTTP_NO_HEADER_INDEX) ||
            FAILED(UrlCombineW(url.c_str(), location, target, &length, 0))) {
            return Finish("the server sent an answer without an address");
        }
        return Tell([to = Utf8(target, std::wcslen(target))](Download& d) {
            const auto redirected = std::move(d.events.redirected);
            d.Close();
            redirected(to);
        });
    }
    if (status != 200) {
        wchar_t text[256] = L"";
        size = sizeof text;
        WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_TEXT, WINHTTP_HEADER_NAME_BY_INDEX, text, &size, WINHTTP_NO_HEADER_INDEX);
        return Finish("the server answered " + std::to_string(status) + " " + Utf8(text, std::wcslen(text)));
    }
    Tell([](Download& d) { d.Read(); });
}

void CALLBACK OnWinHttp(HINTERNET handle, DWORD_PTR context, DWORD event, void* info, DWORD size) {
    auto* d = reinterpret_cast<Download*>(context);
    if (!d) return;  // a handle's before it got its context
    switch (event) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            if (!WinHttpReceiveResponse(handle, nullptr)) d->Finish(Reason(GetLastError()));
            break;
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            d->Answered(handle);
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            if (!size) {
                d->Finish("");
                break;
            }
            d->Tell([size](Download& download) {
                download.events.data(download.buffer, size);  // may destroy the Fetch
                download.Read();                              // (then there is no request any more)
            });
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            d->Finish(Reason(static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError));
            break;
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            // The request's last. (Whoever holds the mutex holds a share of the Download too.)
            std::shared_ptr<Download>(std::move(d->self)).reset();
            break;
        default:
            break;
    }
}

// False: GetLastError says why.
bool Download::Start() {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.c_str(), DWORD(url.size()), 0, &parts)) return false;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    path = path.substr(0, path.find(L'#'));
    // No name for the server to see; the system's proxy.
    session = WinHttpOpen(nullptr, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    if (!session) return false;
    WinHttpSetTimeouts(session, 30000, 30000, 30000, 30000);  // milliseconds without a byte
    connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    if (!connection) return false;
    request = WinHttpOpenRequest(connection, L"GET", path.empty() ? L"/" : path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 WINHTTP_FLAG_REFRESH | (parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    if (!request) return false;
    // A redirect is told, not followed: the updater looks at the address first.
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off)) {
        return false;
    }
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(this);
    if (!WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context) ||
        WinHttpSetStatusCallback(request, OnWinHttp, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        return false;
    }
    self = shared_from_this();
    return WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context) != 0;
}

class WinHttpFetch final : public Fetch {
public:
    explicit WinHttpFetch(std::shared_ptr<Download> download) : download_(std::move(download)) {}
    ~WinHttpFetch() override { download_->Close(); }

private:
    std::shared_ptr<Download> download_;
};

// --- The start of the new version --------------------------------------------------------------
// It is started before this process has ended, and waits for that itself before its main(): it has
// this library too. Which process to wait for is in its environment, as "<handle> <process id>",
// the handle inherited.

constexpr wchar_t kWait[] = L"UNIAPI_UPDATER_WAIT";

const bool waited = [] {
    wchar_t text[64];
    const DWORD size = GetEnvironmentVariableW(kWait, text, 64);
    if (!size || size >= 64) return false;
    SetEnvironmentVariableW(kWait, nullptr);  // not for the programs this one starts
    wchar_t* rest = nullptr;
    const auto handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(std::wcstoull(text, &rest, 10)));
    const DWORD id = DWORD(std::wcstoul(rest, nullptr, 10));
    if (!id || GetProcessId(handle) != id) return false;  // not from there
    WaitForSingleObject(handle, INFINITE);
    CloseHandle(handle);
    return true;
}();

}  // namespace

std::unique_ptr<Fetch> StartFetch(const Post& post, const std::string& url, FetchEvents events) {
    auto download = std::make_shared<Download>();
    download->post = post;
    download->events = std::move(events);
    download->url = Wide(url);
    if (!download->Start()) download->Finish(Reason(GetLastError()));
    return std::make_unique<WinHttpFetch>(std::move(download));
}

bool InstallsHere() {
    wchar_t value[4];
    return GetEnvironmentVariableW(L"UNIAPI_UPDATER_TRY", value, 4) == 1 && value[0] == L'1';
}

std::string RunningProgram() {
    // The system gives the path the program was started from: whether the file there is still this
    // program's is told by what it was the first time (as the Updater is made).
    const std::string program = executablePath();
    const std::string id = FileId(std::filesystem::u8path(program));
    static const std::string first = id;
    return !id.empty() && id == first ? program : "";
}

bool ManagedPlace(const std::string& program) {
    std::string path = program;
    for (char& c : path) c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    // The Store, and the package managers that install into folders the person can write to.
    for (const char* place : {"\\windowsapps\\", "\\scoop\\apps\\", "\\chocolatey\\lib\\", "\\winget\\packages\\"}) {
        if (path.find(place) != std::string::npos) return true;
    }
    return false;
}

bool StartAfterExit(const std::string& program) {
    HANDLE self = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &self, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0)) return false;
    // Only this handle is inherited, whatever else in the process could be.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> memory(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    bool started = false;
    if (InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &self, sizeof self, nullptr, nullptr)) {
            const std::wstring wait = std::to_wstring(reinterpret_cast<uintptr_t>(self)) + L" " + std::to_wstring(GetCurrentProcessId());
            SetEnvironmentVariableW(kWait, wait.c_str());
            std::wstring command = GetCommandLineW();  // as this process was started
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof startup;
            startup.lpAttributeList = list;
            PROCESS_INFORMATION process{};
            started = CreateProcessW(Wide(program).c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                     &startup.StartupInfo, &process) != 0;
            SetEnvironmentVariableW(kWait, nullptr);
            if (started) {
                AllowSetForegroundWindow(process.dwProcessId);  // its window may come to the front, as this one's would
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
            }
        }
        DeleteProcThreadAttributeList(list);
    }
    CloseHandle(self);
    return started;
}

}  // namespace uniapi::updater
