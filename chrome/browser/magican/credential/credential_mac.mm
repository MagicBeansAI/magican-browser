// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_mac.h"

#import <AVFoundation/AVFoundation.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>

#include <dlfcn.h>

#include <atomic>
#include <bit>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/no_destructor.h"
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
constexpr char kUnreachable[] = "Desktop could not reach the Magician API";

class LoginKeychain : public SessionSource {
 public:
  base::expected<std::optional<std::string>, std::string> Read(
      std::string_view service,
      std::string_view account) override {
    // Edge, the macOS identity, and the Android owner anchor are not brokered
    // reads. A 64-hex account is not enough to export those items.
    if (service != kEngineSessionService && service != kSetupAdminService) {
      return base::unexpected(
          std::string("The desktop credential store is unavailable"));
    }
    if (!IsKeychainAccount(account)) {
      return base::unexpected(
          std::string("The desktop credential store is unavailable"));
    }
    // Background brokered reads do not pop a keychain prompt.
    return CopyGenericPassword(service, account, false);
  }

  base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view service,
      std::string_view account) override {
    // Edge, the macOS identity, and the Android owner anchor are not this
    // dialog. One call reads one broker item and may prompt once. Fetch
    // does not call this. The broker runs it off the accept thread.
    if (service != kEngineSessionService && service != kSetupAdminService) {
      return base::unexpected(
          std::string("The desktop credential store is unavailable"));
    }
    if (!IsKeychainAccount(account)) {
      return base::unexpected(
          std::string("The desktop credential store is unavailable"));
    }
    return CopyGenericPassword(service, account, true);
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

// Status only. TCCAccessPreflight does not open or stat a path, so it cannot
// follow MAGICIAN_IMESSAGE_DB_PATH into a Files and Folders prompt, and it
// does not open ~/Library/Messages/chat.db. 0 is granted and 1 is denied,
// matching the other TCC preflight services. Any other code, including a
// missing symbol, stays unknown. The call is a dlsym result, so indirect-call
// CFI would abort here instead of reporting unknown.
DISABLE_CFI_DLSYM std::string FullDiskWord() {
  using PreflightFn = int (*)(CFStringRef, CFDictionaryRef);
  static const PreflightFn fn = []() -> PreflightFn {
    void* handle = dlopen(
        "/System/Library/PrivateFrameworks/TCC.framework/Versions/A/TCC",
        RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
      return nullptr;
    }
    // The handle stays open. A later dlclose would unmap the function.
    void* symbol = dlsym(handle, "TCCAccessPreflight");
    // bit_cast, not memcpy and not a function-pointer reinterpret_cast.
    // Those fail the unsafe-buffers check in this target.
    static_assert(sizeof(PreflightFn) == sizeof(symbol));
    return std::bit_cast<PreflightFn>(symbol);
  }();
  if (!fn) {
    return "unknown";
  }
  return FullDiskWordForPreflight(
      fn(CFSTR("kTCCServiceSystemPolicyAllFiles"), nullptr));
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

std::string FullDiskWordForPreflight(int code) {
  if (code == 0) {
    return "granted";
  }
  if (code == 1) {
    return "missing";
  }
  return "unknown";
}

namespace {

LAContext* AuthenticationContext(bool allow_ui) {
  LAContext* context = [[LAContext alloc] init];
  context.interactionNotAllowed = !allow_ui;
  return context;
}

// A quiet read that needs the ACL dialog must not become a silent miss.
// A prompted read that the user cancels is not success.
std::string KeychainFailure(OSStatus status, bool allow_ui) {
  const bool needs_user = status == errSecInteractionNotAllowed ||
                          status == errSecAuthFailed ||
                          status == errSecUserCanceled;
  if (!allow_ui && needs_user) {
    return std::string(kAuthorizationRequired);
  }
  if (allow_ui &&
      (status == errSecUserCanceled || status == errSecAuthFailed)) {
    return std::string("The keychain authorization was cancelled");
  }
  if (status == errSecInteractionNotAllowed) {
    return std::string(kAuthorizationRequired);
  }
  return std::string("The desktop credential store is unavailable");
}

// Apple's file-based SecItem path does not read kSecUseAuthenticationUI
// or kSecUseAuthenticationContext. Password bytes come from
// SecKeychainItemCopyContent, which prompts unless this process flag is
// off (FB16959400). The flag is process-global, so every copy holds the
// lock until SecItemCopyMatching returns. A prompt sets `PromptInFlight`
// before it waits, so a quiet read does not block on the dialog.
base::Lock& KeychainInteractionLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

std::atomic<bool>& PromptInFlight() {
  static std::atomic<bool> in_flight{false};
  return in_flight;
}

bool PromptIsInFlight() {
  return PromptInFlight().load(std::memory_order_acquire);
}

// Arms the in-flight flag for a prompting copy. Quiet callers observe it
// and return without taking the lock.
class ScopedPromptInFlight {
 public:
  explicit ScopedPromptInFlight(bool arm) : armed_(arm) {
    if (armed_) {
      PromptInFlight().store(true, std::memory_order_release);
    }
  }
  ScopedPromptInFlight(const ScopedPromptInFlight&) = delete;
  ScopedPromptInFlight& operator=(const ScopedPromptInFlight&) = delete;
  ~ScopedPromptInFlight() {
    if (armed_) {
      PromptInFlight().store(false, std::memory_order_release);
    }
  }

 private:
  const bool armed_;
};

// Restores the previous Keychain UI flag. `active()` is false when the
// flag could not be changed. A quiet caller must not copy in that case.
class ScopedKeychainUserInteraction {
 public:
  explicit ScopedKeychainUserInteraction(bool allowed) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (SecKeychainGetUserInteractionAllowed(&was_allowed_) !=
        errSecSuccess) {
      return;
    }
    const Boolean value = static_cast<Boolean>(allowed);
    if (SecKeychainSetUserInteractionAllowed(value) != errSecSuccess) {
      return;
    }
#pragma clang diagnostic pop
    active_ = true;
  }

  ScopedKeychainUserInteraction(const ScopedKeychainUserInteraction&) =
      delete;
  ScopedKeychainUserInteraction& operator=(
      const ScopedKeychainUserInteraction&) = delete;

  ~ScopedKeychainUserInteraction() {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (active_) {
      SecKeychainSetUserInteractionAllowed(was_allowed_);
    }
#pragma clang diagnostic pop
  }

  bool active() const { return active_; }

 private:
  Boolean was_allowed_ = 0;
  bool active_ = false;
};

}  // namespace

base::expected<std::optional<std::string>, std::string> CopyGenericPassword(
    std::string_view service,
    std::string_view account,
    bool allow_ui) {
  if (!IsNamedKeychainService(service) || account.empty()) {
    return base::unexpected(
        std::string("The desktop credential store is unavailable"));
  }
  @autoreleasepool {
    NSMutableDictionary* query = [@{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecReturnData : @YES,
      (id)kSecMatchLimit : (id)kSecMatchLimitOne,
    } mutableCopy];
    if (allow_ui) {
      query[(id)kSecUseAuthenticationContext] = AuthenticationContext(true);
    } else {
      // Data-protection items honor this key. File-based items do not.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      query[(id)kSecUseAuthenticationUI] = (id)kSecUseAuthenticationUIFail;
#pragma clang diagnostic pop
    }
    // A dialog is already up. Do not wait for it and do not copy.
    if (!allow_ui && PromptIsInFlight()) {
      return base::unexpected(std::string(kAuthorizationRequired));
    }
    // Declared outside the lock so the flag stays set until the lock is
    // released. A quiet caller can then return without enqueueing behind
    // the dialog.
    ScopedPromptInFlight prompt(allow_ui);
    CFTypeRef raw = nullptr;
    OSStatus status = errSecNotAvailable;
    {
      base::AutoLock guard(KeychainInteractionLock());
      if (!allow_ui && PromptIsInFlight()) {
        return base::unexpected(std::string(kAuthorizationRequired));
      }
      ScopedKeychainUserInteraction interaction(allow_ui);
      // The legacy copy prompts when this flag stays on. Do not call it.
      if (!allow_ui && !interaction.active()) {
        return base::unexpected(std::string(kAuthorizationRequired));
      }
      status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &raw);
    }
    if (status == errSecItemNotFound) {
      return base::ok(std::optional<std::string>());
    }
    if (status != errSecSuccess || !raw) {
      if (raw) {
        CFRelease(raw);
      }
      return base::unexpected(KeychainFailure(status, allow_ui));
    }
    NSData* data = CFBridgingRelease(raw);
    const base::span<const uint8_t> bytes = base::apple::NSDataToSpan(data);
    if (bytes.size() > kMaxStoredSecretBytes) {
      return base::unexpected(
        std::string("The desktop credential store is unavailable"));
    }
    return base::ok(std::optional<std::string>(
        std::string(base::as_string_view(base::as_chars(bytes)))));
  }
}

bool StoreGenericPassword(std::string_view service,
                          std::string_view account,
                          std::string_view secret,
                          bool allow_ui) {
  if (!IsNamedKeychainService(service) || account.empty() ||
      secret.size() > kMaxStoredSecretBytes) {
    return false;
  }
  @autoreleasepool {
    LAContext* context = AuthenticationContext(allow_ui);
    NSData* data = [NSData dataWithBytes:secret.data() length:secret.size()];
    NSDictionary* query = @{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecUseAuthenticationContext : context,
    };
    NSDictionary* add = @{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecValueData : data,
      (id)kSecUseAuthenticationContext : context,
    };
    OSStatus status = SecItemAdd((__bridge CFDictionaryRef)add, nullptr);
    if (status == errSecDuplicateItem) {
      NSDictionary* update = @{
        (id)kSecValueData : data,
      };
      status = SecItemUpdate((__bridge CFDictionaryRef)query,
                             (__bridge CFDictionaryRef)update);
    }
    return status == errSecSuccess;
  }
}

bool DeleteGenericPassword(std::string_view service,
                           std::string_view account,
                           bool allow_ui) {
  if (!IsNamedKeychainService(service) || account.empty()) {
    return false;
  }
  @autoreleasepool {
    LAContext* context = AuthenticationContext(allow_ui);
    NSDictionary* query = @{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecUseAuthenticationContext : context,
    };
    return SecItemDelete((__bridge CFDictionaryRef)query) == errSecSuccess;
  }
}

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
