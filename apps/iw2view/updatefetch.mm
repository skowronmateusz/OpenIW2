#import <Foundation/Foundation.h>

#include "updatefetch.h"

namespace iw2 {

// An ephemeral session: no cookies, no cache, no credentials stored. Only the user agent and the Accept header are sent.
ui::HttpResponse httpGetNative(const std::string& url, const std::string& userAgent, double timeoutSec) {
    @autoreleasepool {
        NSURL* u = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        if (!u) return {};
        NSURLSessionConfiguration* cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        cfg.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
        cfg.HTTPShouldSetCookies = NO;
        cfg.URLCredentialStorage = nil;
        cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalAndRemoteCacheData;
        cfg.timeoutIntervalForRequest = timeoutSec;
        cfg.timeoutIntervalForResource = timeoutSec;
        NSURLSession* session = [NSURLSession sessionWithConfiguration:cfg];
        NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:u];
        req.HTTPMethod = @"GET";
        [req setValue:[NSString stringWithUTF8String:userAgent.c_str()] forHTTPHeaderField:@"User-Agent"];
        [req setValue:@"application/vnd.github+json" forHTTPHeaderField:@"Accept"];
        __block ui::HttpResponse out;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        NSURLSessionDataTask* task = [session dataTaskWithRequest:req
                                                 completionHandler:^(NSData* data, NSURLResponse* resp, NSError* err) {
                                                     if (!err && [resp isKindOfClass:[NSHTTPURLResponse class]]) {
                                                         out.status = int(((NSHTTPURLResponse*)resp).statusCode);
                                                         if (data) out.body.assign(static_cast<const char*>(data.bytes), data.length);
                                                     }
                                                     dispatch_semaphore_signal(sem);
                                                 }];
        [task resume];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, int64_t((timeoutSec + 2.0) * NSEC_PER_SEC)));
        [task cancel];
        [session finishTasksAndInvalidate];
        return out;
    }
}

} // namespace iw2
