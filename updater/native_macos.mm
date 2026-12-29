// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// The updater on macOS: downloads with NSURLSession.

#include "native.hpp"

#include "disk.hpp"

#include <uniapi/uniapi.hpp>

#import <Foundation/Foundation.h>

#include <cstdlib>
#include <filesystem>
#include <utility>

namespace {

struct Download {
    uniapi::updater::FetchEvents events;
    bool wanted = true;  // the Fetch is there
};

}  // namespace

// Everything here runs on the main queue, the UI thread's.
@interface UniapiUpdaterDownload : NSObject <NSURLSessionDataDelegate> {
@public
    std::shared_ptr<Download> _download;
}
@end

@implementation UniapiUpdaterDownload

// The last event. The handler may destroy the Fetch.
- (void)finish:(const std::string&)error {
    const std::shared_ptr<Download> download = _download;
    if (!download->wanted) return;
    download->wanted = false;
    const auto done = std::move(download->events.done);
    download->events = {};
    done(error);
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler {
    completionHandler(nil);  // not followed here: the updater looks at the address first
    [task cancel];
    const std::shared_ptr<Download> download = _download;
    if (!download->wanted) return;
    const char* text = request.URL.absoluteString.UTF8String;
    if (!text) return [self finish:"the server sent an answer without an address"];
    const std::string url = text;
    download->wanted = false;
    const auto redirected = std::move(download->events.redirected);
    download->events = {};
    redirected(url);
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    const NSInteger status = [response isKindOfClass:[NSHTTPURLResponse class]] ? ((NSHTTPURLResponse*)response).statusCode : 0;
    if (status == 200 && _download->wanted) return completionHandler(NSURLSessionResponseAllow);
    completionHandler(NSURLSessionResponseCancel);
    [self finish:"the server answered " + std::to_string(status) + " " + ([NSHTTPURLResponse localizedStringForStatusCode:status].UTF8String ?: "")];
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveData:(NSData*)data {
    const std::shared_ptr<Download> download = _download;
    [data enumerateByteRangesUsingBlock:^(const void* bytes, NSRange range, BOOL* stop) {
        if (download->wanted) download->events.data(static_cast<const char*>(bytes), range.length);
        if (!download->wanted) *stop = YES;
    }];
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
    [self finish:error ? std::string(error.localizedDescription.UTF8String ?: "the download failed") : std::string()];
}

@end

namespace uniapi::updater {

namespace {

class SessionFetch final : public Fetch {
public:
    SessionFetch(NSURLSession* session, std::shared_ptr<Download> download) : session_(session), download_(std::move(download)) {}
    ~SessionFetch() override {
        // From within one of its events too: the handler that runs keeps what it needs.
        download_->wanted = false;
        [session_ invalidateAndCancel];  // which lets go of the delegate
    }

private:
    NSURLSession* session_;
    std::shared_ptr<Download> download_;
};

}  // namespace

std::unique_ptr<Fetch> StartFetch(const Post& post, const std::string& url, FetchEvents events) {
    auto download = std::make_shared<Download>();
    download->events = std::move(events);
    // Nothing kept, nothing told: no cookies, no cache, no saved passwords.
    NSURLSessionConfiguration* configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    configuration.HTTPCookieStorage = nil;
    configuration.URLCache = nil;
    configuration.URLCredentialStorage = nil;
    configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    configuration.timeoutIntervalForRequest = 30;  // seconds without a byte
    // Else the system's version and the person's languages go along.
    configuration.HTTPAdditionalHeaders = @{@"User-Agent" : @"uniapi", @"Accept-Language" : @"*", @"Accept-Encoding" : @"identity"};
    UniapiUpdaterDownload* delegate = [UniapiUpdaterDownload new];
    delegate->_download = download;
    NSURLSession* session = [NSURLSession sessionWithConfiguration:configuration delegate:delegate delegateQueue:[NSOperationQueue mainQueue]];
    NSURL* address = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()] ?: @""];
    if (address) {
        [[session dataTaskWithURL:address] resume];
    } else {  // said from the event loop, as everything is
        post([delegate] { [delegate finish:"that isn't an address"]; });
    }
    return std::make_unique<SessionFetch>(session, std::move(download));
}

bool InstallsHere() {
    const char* value = std::getenv("UNIAPI_UPDATER_TRY");
    return value && std::string(value) == "1";
}

std::string RunningProgram() {
    // The system gives the path the program was started from: whether the file there is still this
    // program's is told by what it was the first time (as the Updater is made).
    const std::string program = executablePath();
    const std::string id = FileId(program);
    static const std::string first = id;
    return !id.empty() && id == first ? program : "";
}

bool ManagedPlace(const std::string& program) {
    for (const char* place : {"/System/", "/usr/", "/bin/", "/sbin/", "/opt/homebrew/", "/opt/local/", "/nix/"}) {
        if (program.rfind(place, 0) == 0) return program.rfind("/usr/local/", 0) != 0 || program.rfind("/usr/local/Cellar/", 0) == 0;
    }
    // Started straight from its download: macOS runs it from a read-only place of its own.
    if (program.find("/AppTranslocation/") != std::string::npos) return true;
    // From the App Store.
    const size_t contents = program.rfind("/MacOS/");
    std::error_code error;
    return contents != std::string::npos && std::filesystem::exists(program.substr(0, contents) + "/_MASReceipt", error);
}

}  // namespace uniapi::updater
