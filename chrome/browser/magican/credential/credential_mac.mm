// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/time/time.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::credential {

void Wipe(std::string* value) {
  if (!value) {
    return;
  }
  for (char& c : *value) {
    volatile char* p = &c;
    *p = '\0';
  }
  value->clear();
}

std::string Utf8(NSString* text) {
  if (!text) {
    return std::string();
  }
  return base::SysNSStringToUTF8(text);
}

namespace {

constexpr base::TimeDelta kFetchBudget = base::Seconds(20);
constexpr char kStoreUnavailable[] =
    "The desktop credential store is unavailable";
constexpr char kUnreachable[] = "Desktop could not reach the Magician API";

class LoginKeychain : public SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view service,
      std::string_view account) override {
    if (!IsNamedKeychainService(service) || !IsKeychainAccount(account)) {
      return base::unexpected(std::string(kStoreUnavailable));
    }
    @autoreleasepool {
      NSDictionary* query = @{
        (id)kSecClass : (id)kSecClassGenericPassword,
        (id)kSecAttrService : base::SysUTF8ToNSString(service),
        (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
        (id)kSecReturnData : @YES,
        (id)kSecMatchLimit : (id)kSecMatchLimitOne,
      };
      CFTypeRef raw = nullptr;
      const OSStatus status =
          SecItemCopyMatching((__bridge CFDictionaryRef)query, &raw);
      if (status == errSecItemNotFound) {
        return base::ok(std::optional<std::string>());
      }
      if (status != errSecSuccess || !raw) {
        if (raw) {
          CFRelease(raw);
        }
        return base::unexpected(std::string(kStoreUnavailable));
      }
      NSData* data = CFBridgingRelease(raw);
      const base::span<const uint8_t> bytes = base::apple::NSDataToSpan(data);
      if (bytes.size() > kMaxStoredSecretBytes) {
        return base::unexpected(std::string(kStoreUnavailable));
      }
      return base::ok(std::optional<std::string>(
          std::string(base::as_string_view(base::as_chars(bytes)))));
    }
  }
};

}  // namespace
}  // namespace magican::credential

// Named so the Objective-C delegate can call it. An anonymous-namespace
// type is not a reliable qualified name from an @implementation.
namespace magican::credential {
namespace fetch_detail {

// One in-flight fetch. Callbacks may run after Send() has copied the result
// out; `finished` makes those callbacks leave the fields alone.
struct FetchState {
  base::Lock lock;
  base::WaitableEvent done{base::WaitableEvent::ResetPolicy::MANUAL,
                           base::WaitableEvent::InitialState::NOT_SIGNALED};
  bool finished = false;
  bool failed = false;
  bool too_large = false;
  int status = 0;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
};

void NoteResponse(const std::shared_ptr<FetchState>& state,
                  NSHTTPURLResponse* response) {
  base::AutoLock guard(state->lock);
  if (state->finished || state->status != 0) {
    return;
  }
  state->status = static_cast<int>(response.statusCode);
  NSDictionary* fields = response.allHeaderFields;
  for (NSString* key in fields) {
    if (![key isKindOfClass:[NSString class]]) {
      continue;
    }
    const std::string name = base::ToLowerASCII(Utf8(key));
    if (name != "content-type" && name != "etag" && name != "location") {
      continue;
    }
    id value = fields[key];
    if (![value isKindOfClass:[NSString class]]) {
      continue;
    }
    state->headers.emplace_back(name, Utf8(value));
  }
}

// True when the body crossed the cap and the caller should cancel the task
// without holding `state->lock` (cancel can re-enter the delegate).
bool AppendBody(const std::shared_ptr<FetchState>& state, NSData* data) {
  base::AutoLock guard(state->lock);
  if (state->finished || state->too_large) {
    return state->too_large && !state->finished;
  }
  const base::span<const uint8_t> bytes = base::apple::NSDataToSpan(data);
  if (bytes.size() > kMaxResponseBodyBytes ||
      state->body.size() > kMaxResponseBodyBytes - bytes.size()) {
    state->too_large = true;
    Wipe(&state->body);
    return true;
  }
  state->body.append(base::as_string_view(base::as_chars(bytes)));
  return false;
}

void Finish(const std::shared_ptr<FetchState>& state, bool failed) {
  base::AutoLock guard(state->lock);
  if (state->finished) {
    return;
  }
  state->finished = true;
  state->failed = failed;
  state->done.Signal();
}

}  // namespace fetch_detail
}  // namespace magican::credential

@interface MagicanCredentialFetchDelegate
    : NSObject <NSURLSessionDataDelegate>
- (instancetype)initWithState:
    (std::shared_ptr<magican::credential::fetch_detail::FetchState>)state;
@end

@implementation MagicanCredentialFetchDelegate {
  std::shared_ptr<magican::credential::fetch_detail::FetchState> state_;
}

- (instancetype)initWithState:
    (std::shared_ptr<magican::credential::fetch_detail::FetchState>)state {
  if ((self = [super init])) {
    state_ = std::move(state);
  }
  return self;
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))handler {
  if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
    NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
    magican::credential::fetch_detail::NoteResponse(state_, http);
    const NSInteger code = http.statusCode;
    if (code >= 300 && code < 400) {
      handler(NSURLSessionResponseCancel);
      return;
    }
  }
  handler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session
                  task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))handler {
  magican::credential::fetch_detail::NoteResponse(state_, response);
  handler(nil);
}

- (void)URLSession:(NSURLSession*)session
          dataTask:(NSURLSessionDataTask*)task
    didReceiveData:(NSData*)data {
  if (magican::credential::fetch_detail::AppendBody(state_, data)) {
    [task cancel];
  }
}

- (void)URLSession:(NSURLSession*)session
                    task:(NSURLSessionTask*)task
    didCompleteWithError:(NSError*)error {
  // A refused redirect completes as cancelled after the 3xx was recorded.
  // The NSError text can contain the URL, so it is not copied or logged.
  // Cancelled is the refused-redirect path and the over-cap path. Any other
  // error drops the body, including a body that already had a status line.
  const bool cancelled = error && error.code == NSURLErrorCancelled;
  magican::credential::fetch_detail::Finish(state_, error && !cancelled);
}

@end

namespace magican::credential {
namespace {

class UrlSessionTransport : public FetchTransport {
 public:
  base::expected<InboundHttp, std::string> Send(
      const OutboundHttp& outbound) override {
    @autoreleasepool {
      NSURL* url = [NSURL URLWithString:base::SysUTF8ToNSString(outbound.url)];
      if (!url || !url.scheme) {
        return base::unexpected(std::string(kUnreachable));
      }
      NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
      request.HTTPMethod = base::SysUTF8ToNSString(outbound.method);
      request.timeoutInterval = kFetchBudget.InSecondsF();
      request.HTTPShouldHandleCookies = NO;
      request.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
      for (const auto& [name, value] : outbound.headers) {
        [request setValue:base::SysUTF8ToNSString(value)
            forHTTPHeaderField:base::SysUTF8ToNSString(name)];
      }
      if (outbound.has_body) {
        const base::span<const uint8_t> bytes =
            base::as_byte_span(outbound.body);
        request.HTTPBody = [NSData dataWithBytes:bytes.data()
                                          length:bytes.size()];
      }

      auto state = std::make_shared<fetch_detail::FetchState>();
      MagicanCredentialFetchDelegate* delegate =
          [[MagicanCredentialFetchDelegate alloc] initWithState:state];
      NSURLSessionConfiguration* config =
          [NSURLSessionConfiguration ephemeralSessionConfiguration];
      config.timeoutIntervalForRequest = kFetchBudget.InSecondsF();
      config.timeoutIntervalForResource = kFetchBudget.InSecondsF();
      config.HTTPShouldSetCookies = NO;
      config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
      config.URLCache = nil;
      config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
      NSOperationQueue* queue = [[NSOperationQueue alloc] init];
      queue.maxConcurrentOperationCount = 1;
      NSURLSession* session = [NSURLSession sessionWithConfiguration:config
                                                            delegate:delegate
                                                       delegateQueue:queue];
      NSURLSessionDataTask* task = [session dataTaskWithRequest:request];
      [task resume];
      const bool signaled =
          state->done.TimedWait(kFetchBudget + base::Seconds(5));
      InboundHttp inbound;
      bool failed = false;
      bool too_large = false;
      {
        base::AutoLock guard(state->lock);
        state->finished = true;
        failed = !signaled || state->failed || state->status == 0;
        too_large = state->too_large;
        inbound.status = state->status;
        inbound.headers = state->headers;
        inbound.body = std::move(state->body);
      }
      [task cancel];
      [session invalidateAndCancel];
      if (too_large) {
        Wipe(&inbound.body);
        inbound.body.assign(kMaxResponseBodyBytes + 1, '\0');
        inbound.status = inbound.status == 0 ? 200 : inbound.status;
        return inbound;
      }
      if (failed) {
        return base::unexpected(std::string(kUnreachable));
      }
      return inbound;
    }
  }
};

std::string MicrophoneWord() {
  switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
    case AVAuthorizationStatusAuthorized:
      return "granted";
    case AVAuthorizationStatusDenied:
    case AVAuthorizationStatusRestricted:
      return "missing";
    case AVAuthorizationStatusNotDetermined:
    default:
      return "unknown";
  }
}

std::string FullDiskWord() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  base::FilePath path;
  if (std::optional<std::string> override_path =
          env->GetVar("MAGICIAN_IMESSAGE_DB_PATH");
      override_path && !override_path->empty()) {
    path = base::FilePath(*override_path);
  } else {
    base::FilePath home;
    if (std::optional<std::string> from_env = env->GetVar("HOME");
        from_env && !from_env->empty()) {
      home = base::FilePath(*from_env);
    } else {
      base::PathService::Get(base::DIR_HOME, &home);
    }
    if (home.empty()) {
      return "unknown";
    }
    path = home.Append("Library").Append("Messages").Append("chat.db");
  }
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (file.IsValid()) {
    return "granted";
  }
  if (file.error_details() == base::File::FILE_ERROR_ACCESS_DENIED) {
    return "missing";
  }
  return "unknown";
}

class MacTccStatus : public TccStatusSource {
 public:
  TccStatuses Read() override {
    TccStatuses statuses;
    statuses.microphone = MicrophoneWord();
    statuses.accessibility = AXIsProcessTrusted() ? "granted" : "missing";
    statuses.screen_recording =
        CGPreflightScreenCaptureAccess() ? "granted" : "missing";
    statuses.full_disk_access = FullDiskWord();
    return statuses;
  }
};

}  // namespace

std::unique_ptr<SessionSource> CreateLoginKeychain() {
  return std::make_unique<LoginKeychain>();
}

std::unique_ptr<FetchTransport> CreateUrlSessionTransport() {
  return std::make_unique<UrlSessionTransport>();
}

std::unique_ptr<TccStatusSource> CreateMacTccStatus() {
  return std::make_unique<MacTccStatus>();
}

}  // namespace magican::credential
