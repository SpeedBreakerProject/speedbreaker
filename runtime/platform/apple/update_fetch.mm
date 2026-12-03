// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See update/fetch.h.
//
// macOS and iOS: NSURLSession (Foundation only, so it builds for both), in
// an ephemeral session of its own: no cookies sent or kept, no cache, no
// stored credentials, the system's proxy settings and certificates. Besides
// our headers CFNetwork sends Connection, Accept-Encoding and Cache-Control
// (no-cache); Accept-Language is set to a fixed "en". Manual
// reference counting like the rest of the runtime: the session is
// invalidated (which releases it) whether the request ends or is cut off.
//
// The completion handler can run after Fetch has given up waiting (the
// deadline is the request's timeout plus two seconds): what it writes lives
// in a shared_ptr the block holds, so it never touches a returned frame.
//
// Download (texture packs, mods/download.cpp): a data task with a delegate on
// a serial queue of its own that appends to the part as the bytes come
// (Range from its size), the same contract as fetch_curl.cpp's: an error
// status writes nothing, a 200 to a Range request is rangeRefused, redirects
// https only (at most kMaxRedirects), a stall of timeoutSeconds ends it,
// `cancel` is polled every 100 ms. Accept-Encoding is "identity", so what
// lands in the part is the file's own bytes (the SHA-256 is checked on them).
#include <update/fetch.h>

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <format>
#include <memory>
#include <mutex>
#include <system_error>

#import <Foundation/Foundation.h>

namespace update
{
    namespace
    {
        struct Pending
        {
            std::mutex mutex;
            std::condition_variable done;
            bool finished = false;
            Fetched result;
        };

        // NSURLErrorDomain's codes as the transport's outcomes.
        Transport FromError(NSError* error)
        {
            if (![error.domain isEqualToString:NSURLErrorDomain])
                return Transport::Failed;
            switch (error.code)
            {
            case NSURLErrorNotConnectedToInternet:
            case NSURLErrorCannotFindHost:
            case NSURLErrorCannotConnectToHost:
            case NSURLErrorNetworkConnectionLost:
            case NSURLErrorDNSLookupFailed:
            case NSURLErrorInternationalRoamingOff:
            case NSURLErrorDataNotAllowed:
            case NSURLErrorCallIsActive:
                return Transport::Offline;
            case NSURLErrorTimedOut:
                return Transport::Timeout;
            case NSURLErrorSecureConnectionFailed:
            case NSURLErrorServerCertificateHasBadDate:
            case NSURLErrorServerCertificateUntrusted:
            case NSURLErrorServerCertificateHasUnknownRoot:
            case NSURLErrorServerCertificateNotYetValid:
            case NSURLErrorClientCertificateRejected:
            case NSURLErrorClientCertificateRequired:
            case NSURLErrorAppTransportSecurityRequiresSecureConnection:
                return Transport::Secure;
            case NSURLErrorDataLengthExceedsMaximum:
                return Transport::TooLarge;
            case NSURLErrorBadServerResponse:
            case NSURLErrorCannotDecodeRawData:
            case NSURLErrorCannotDecodeContentData:
            case NSURLErrorCannotParseResponse:
                return Transport::Garbled;
            default:
                return Transport::Failed;
            }
        }

        NSString* String(const std::string& text)
        {
            return [NSString stringWithUTF8String:text.c_str()] ?: @"";
        }
    }

    Fetched Fetch(const Request& request)
    {
        auto pending = std::make_shared<Pending>();
        NSURLSession* session = nil;
        NSURLSessionDataTask* task = nil;
        @autoreleasepool
        {
            NSURL* url = [NSURL URLWithString:String(request.url)];
            NSString* scheme = url.scheme.lowercaseString;
            if (!url || !url.host || !([scheme isEqualToString:@"https"] || (request.allowHttp && [scheme isEqualToString:@"http"])))
            {
                Fetched result;
                result.detail = "not an https address";
                return result;
            }
            NSURLSessionConfiguration* config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
            config.timeoutIntervalForRequest = request.timeoutSeconds;
            config.timeoutIntervalForResource = request.timeoutSeconds;
            config.requestCachePolicy = NSURLRequestReloadIgnoringLocalAndRemoteCacheData;
            config.URLCache = nil;
            config.HTTPCookieStorage = nil;
            config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
            config.HTTPShouldSetCookies = NO;
            config.URLCredentialStorage = nil;
            config.waitsForConnectivity = NO;
            NSMutableURLRequest* get = [NSMutableURLRequest requestWithURL:url
                                                               cachePolicy:NSURLRequestReloadIgnoringLocalAndRemoteCacheData
                                                           timeoutInterval:request.timeoutSeconds];
            get.HTTPMethod = @"GET";
            get.HTTPShouldHandleCookies = NO;
            [get setValue:String(request.userAgent) forHTTPHeaderField:@"User-Agent"];
            // CFNetwork would add the system's languages ("en-US,en;q=0.9"):
            // a fixed one says nothing about the player (curl sends none).
            [get setValue:@"en" forHTTPHeaderField:@"Accept-Language"];
            for (const auto& [name, value] : request.headers)
                [get setValue:String(value) forHTTPHeaderField:String(name)];

            const size_t maxBytes = request.maxBytes;
            session = [[NSURLSession sessionWithConfiguration:config] retain];
            task = [[session dataTaskWithRequest:get
                               completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                                   Fetched result;
                                   if (error)
                                   {
                                       result.transport = FromError(error);
                                       result.detail = std::format("{} {}", error.domain.UTF8String ?: "", int64_t(error.code));
                                   }
                                   else if (![response isKindOfClass:[NSHTTPURLResponse class]])
                                   {
                                       result.transport = Transport::Garbled;
                                       result.detail = "not an HTTP answer";
                                   }
                                   else if (data.length > maxBytes)
                                   {
                                       result.transport = Transport::TooLarge;
                                       result.detail = std::format("{} bytes", uint64_t(data.length));
                                   }
                                   else
                                   {
                                       NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
                                       result.transport = Transport::Ok;
                                       result.response.status = int(http.statusCode);
                                       for (NSString* key in http.allHeaderFields)
                                       {
                                           id value = http.allHeaderFields[key];
                                           if (![key isKindOfClass:[NSString class]] || ![value isKindOfClass:[NSString class]])
                                               continue;
                                           std::string name = key.lowercaseString.UTF8String ?: "";
                                           result.response.headers.emplace_back(std::move(name), [(NSString*)value UTF8String] ?: "");
                                       }
                                       if (data.length)
                                           result.response.body.assign(static_cast<const char*>(data.bytes), data.length);
                                   }
                                   std::lock_guard lock(pending->mutex);
                                   pending->result = std::move(result);
                                   pending->finished = true;
                                   pending->done.notify_all();
                               }] retain];
            [task resume];
        }

        Fetched result;
        bool finished;
        {
            std::unique_lock lock(pending->mutex);
            finished = pending->done.wait_for(lock, std::chrono::duration<double>(request.timeoutSeconds + 2.0), [&] { return pending->finished; });
            if (finished)
                result = std::move(pending->result);
        }
        if (finished)
            [session finishTasksAndInvalidate];
        else
        {
            [task cancel];
            [session invalidateAndCancel];
            result.transport = Transport::Timeout;
            result.detail = "no answer by the deadline";
        }
        [task release];
        [session release];
        return result;
    }

    namespace
    {
        // What the delegate writes and the job thread waits on.
        struct DownloadState
        {
            std::mutex mutex;
            std::condition_variable done;
            bool finished = false;
            std::string part;
            uint64_t startSize = 0;   // the part's size when the request went out
            bool allowHttp = false;
            int redirects = 0;
            FILE* out = nullptr;      // open while a 200/206 is being written
            std::atomic<uint64_t> written{ 0 };
            bool decided = false;     // the delegate ended the task itself (status below)
            Downloaded result;
        };

        // "bytes 100-199/200" -> 100; -1 if it isn't one.
        int64_t RangeStart(NSString* contentRange)
        {
            if (![contentRange isKindOfClass:[NSString class]])
                return -1;
            const std::string text = contentRange.UTF8String ?: "";
            if (!text.starts_with("bytes "))
                return -1;
            int64_t n = 0;
            size_t i = 6;
            if (i >= text.size() || text[i] < '0' || text[i] > '9')
                return -1;
            for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; i++)
                n = n * 10 + (text[i] - '0');
            return i < text.size() && text[i] == '-' ? n : -1;
        }
    }
}

@interface SBDownloadDelegate : NSObject <NSURLSessionDataDelegate>
{
@public
    std::shared_ptr<update::DownloadState> state;
}
@end

@implementation SBDownloadDelegate
- (void)URLSession:(NSURLSession*)session
              task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler
{
    // https to https only (curl: --proto-redir =https), at most kMaxRedirects.
    const bool https = [request.URL.scheme.lowercaseString isEqualToString:@"https"];
    if (!https || ++state->redirects > update::kMaxRedirects)
    {
        std::lock_guard lock(state->mutex);
        state->result.detail = https ? "too many redirects" : "a redirect away from https";
        completionHandler(nil);  // the 3xx itself becomes the answer
        return;
    }
    completionHandler(request);
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)dataTask
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler
{
    std::lock_guard lock(state->mutex);
    if (![response isKindOfClass:[NSHTTPURLResponse class]])
    {
        state->decided = true;
        state->result.transport = update::Transport::Garbled;
        state->result.detail = "not an HTTP answer";
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
    const int status = int(http.statusCode);
    state->result.status = status;
    bool write = false;
    if (status == 206)
    {
        // Must continue where the part ends.
        id range = http.allHeaderFields[@"Content-Range"];
        if (update::RangeStart(range) == int64_t(state->startSize))
            write = true;
        else
        {
            state->result.rangeRefused = true;
            state->result.detail = "a 206 that doesn't continue the part";
        }
    }
    else if (status == 200)
    {
        if (state->startSize)
        {
            state->result.rangeRefused = true;  // the whole file again: start over
            state->result.detail = "HTTP 200 to a Range request";
        }
        else
            write = true;
    }
    if (write)
    {
        state->out = std::fopen(state->part.c_str(), "ab");
        if (!state->out)
        {
            state->decided = true;
            state->result.writeFailed = true;
            state->result.detail = std::format("can't open the part: {}",
                std::generic_category().message(errno));
            completionHandler(NSURLSessionResponseCancel);
            return;
        }
        completionHandler(NSURLSessionResponseAllow);
        return;
    }
    // An error status (or a refused range): nothing is written (curl --fail).
    state->decided = true;
    state->result.transport = update::Transport::Ok;
    if (state->result.detail.empty())
        state->result.detail = std::format("HTTP {}", status);
    completionHandler(NSURLSessionResponseCancel);
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)dataTask didReceiveData:(NSData*)data
{
    std::lock_guard lock(state->mutex);
    if (!state->out || state->decided)
        return;
    __block bool failed = false;
    [data enumerateByteRangesUsingBlock:^(const void* bytes, NSRange range, BOOL* stop) {
        if (std::fwrite(bytes, 1, range.length, state->out) != range.length)
        {
            failed = true;
            *stop = YES;
        }
    }];
    if (failed)
    {
        state->decided = true;
        state->result.writeFailed = true;
        state->result.transport = update::Transport::Failed;
        state->result.detail = std::format("can't write the part: {}",
            std::generic_category().message(errno));
        [dataTask cancel];
        return;
    }
    state->written += data.length;
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error
{
    std::lock_guard lock(state->mutex);
    if (state->out)
    {
        if (std::fclose(state->out) != 0 && !state->decided)
        {
            state->decided = true;
            state->result.writeFailed = true;
            state->result.transport = update::Transport::Failed;
            state->result.detail = "can't write the part (close)";
        }
        state->out = nullptr;
    }
    if (!state->decided)
    {
        if (error)
        {
            state->result.transport = update::FromError(error);
            state->result.detail = std::format("{} {}", error.domain.UTF8String ?: "", int64_t(error.code));
        }
        else
            state->result.transport = update::Transport::Ok;
    }
    state->finished = true;
    state->done.notify_all();
}
@end

namespace update
{
    Fetched Head(const Request&)
    {
        // Nothing on macOS and iOS asks for one (the pack list gives the size).
        return { .transport = Transport::Unavailable, .response = {}, .detail = "not on this platform" };
    }

    Downloaded Download(const Request& request, const std::filesystem::path& part,
        const std::function<void(uint64_t)>& progress, const std::atomic<bool>& cancel)
    {
        auto state = std::make_shared<DownloadState>();
        state->part = part.string();
        state->allowHttp = request.allowHttp;
        std::error_code ec;
        const auto size = std::filesystem::file_size(part, ec);
        state->startSize = ec ? 0 : uint64_t(size);

        NSURLSession* session = nil;
        NSURLSessionDataTask* task = nil;
        SBDownloadDelegate* delegate = nil;
        NSOperationQueue* queue = nil;
        @autoreleasepool
        {
            NSURL* url = [NSURL URLWithString:String(request.url)];
            NSString* scheme = url.scheme.lowercaseString;
            if (!url || !url.host || !([scheme isEqualToString:@"https"] || (request.allowHttp && [scheme isEqualToString:@"http"])))
            {
                Downloaded result;
                result.detail = "not an https address";
                return result;
            }
            NSURLSessionConfiguration* config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
            config.timeoutIntervalForRequest = request.timeoutSeconds;  // a stall
            config.timeoutIntervalForResource = 7 * 24 * 3600.0;        // no total limit
            config.requestCachePolicy = NSURLRequestReloadIgnoringLocalAndRemoteCacheData;
            config.URLCache = nil;
            config.HTTPCookieStorage = nil;
            config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
            config.HTTPShouldSetCookies = NO;
            config.URLCredentialStorage = nil;
            config.waitsForConnectivity = NO;
            NSMutableURLRequest* get = [NSMutableURLRequest requestWithURL:url
                                                               cachePolicy:NSURLRequestReloadIgnoringLocalAndRemoteCacheData
                                                           timeoutInterval:request.timeoutSeconds];
            get.HTTPMethod = @"GET";
            get.HTTPShouldHandleCookies = NO;
            [get setValue:String(request.userAgent) forHTTPHeaderField:@"User-Agent"];
            [get setValue:@"en" forHTTPHeaderField:@"Accept-Language"];
            [get setValue:@"identity" forHTTPHeaderField:@"Accept-Encoding"];
            if (state->startSize)
                [get setValue:[NSString stringWithFormat:@"bytes=%llu-", (unsigned long long)state->startSize]
                    forHTTPHeaderField:@"Range"];
            for (const auto& [name, value] : request.headers)
                [get setValue:String(value) forHTTPHeaderField:String(name)];

            queue = [[NSOperationQueue alloc] init];
            queue.maxConcurrentOperationCount = 1;
            delegate = [[SBDownloadDelegate alloc] init];
            delegate->state = state;
            // The session keeps the delegate until it's invalidated.
            session = [[NSURLSession sessionWithConfiguration:config delegate:delegate delegateQueue:queue] retain];
            task = [[session dataTaskWithRequest:get] retain];
            [task resume];
        }

        bool cancelled = false;
        uint64_t reported = ~uint64_t(0);
        for (;;)
        {
            {
                std::unique_lock lock(state->mutex);
                if (state->done.wait_for(lock, std::chrono::milliseconds(100), [&] { return state->finished; }))
                    break;
            }
            if (!cancelled && cancel.load())
            {
                cancelled = true;
                [task cancel];  // didCompleteWithError follows
            }
            const uint64_t have = state->startSize + state->written.load();
            if (progress && have != reported)
            {
                reported = have;
                progress(have);
            }
        }
        [session finishTasksAndInvalidate];
        [task release];
        [session release];
        [delegate release];
        [queue release];

        Downloaded result;
        {
            std::lock_guard lock(state->mutex);
            result = state->result;
        }
        if (progress)
            progress(state->startSize + state->written.load());
        if (cancelled && !result.writeFailed)
        {
            result.cancelled = true;
            result.transport = Transport::Failed;
            result.detail = "cancelled";
        }
        return result;
    }
}
