// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_mac.h"

#include "chrome/browser/magican/credential/credential_mac_test_support.h"

#import <AVFoundation/AVFoundation.h>
#import <CFNetwork/CFNetwork.h>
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
#include "base/apple/scoped_cftyperef.h"
#include "base/check_is_test.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/memory/stack_allocated.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/time/time.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#include "chrome/browser/magican/os/credential_store.h"
#include "chrome/browser/magican/os/credential_store_mutation.h"
#include "chrome/browser/magican/os/permission_status.h"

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
constexpr char kUnreachable[] = "Desktop could not reach the Magican API";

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
  ResponseChunkHandler on_chunk;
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

void Finish(const std::shared_ptr<FetchState>& state, bool failed);

// True when the body crossed the cap and the caller should cancel the task
// without holding `state->lock` (cancel can re-enter the delegate).
bool AppendBody(const std::shared_ptr<FetchState>& state, NSData* data) {
  const base::span<const uint8_t> bytes = base::apple::NSDataToSpan(data);
  ResponseChunkHandler on_chunk;
  {
    base::AutoLock guard(state->lock);
    if (state->finished || state->too_large) {
      return state->too_large && !state->finished;
    }
    if (bytes.size() > kMaxResponseBodyBytes ||
        state->body.size() > kMaxResponseBodyBytes - bytes.size()) {
      state->too_large = true;
      Wipe(&state->body);
      return true;
    }
    state->body.append(base::as_string_view(base::as_chars(bytes)));
    on_chunk = state->on_chunk;
  }
  if (on_chunk && !on_chunk.Run(base::as_string_view(base::as_chars(bytes)))) {
    Finish(state, /*failed=*/true);
    return true;
  }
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

class UrlSessionTransport : public FetchTransport,
                            public StreamingFetchTransport {
 public:
  explicit UrlSessionTransport(bool direct, base::TimeDelta budget = kFetchBudget)
      : direct_(direct), budget_(budget) {}

  base::expected<InboundHttp, std::string> Send(
      const OutboundHttp& outbound) override {
    return SendInternal(outbound, {}, {}, nullptr);
  }

  base::expected<InboundHttp, std::string> SendStreaming(
      const OutboundHttp& outbound,
      ResponseChunkHandler on_chunk) override {
    return SendInternal(outbound, std::move(on_chunk), {}, nullptr);
  }

  GuardedSendResult SendWithAdmission(
      const OutboundHttp& outbound,
      base::RepeatingCallback<bool()> admit) override {
    if (admit.is_null())
      return {};
    bool admitted = false;
    auto result = SendInternal(outbound, {}, std::move(admit), &admitted);
    GuardedSendResult guarded;
    if (admitted) {
      guarded.state = GuardedSendState::kMayHaveWritten;
      if (result.has_value())
        guarded.response = std::move(*result);
    }
    return guarded;
  }

 private:
  base::expected<InboundHttp, std::string> SendInternal(
      const OutboundHttp& outbound,
      ResponseChunkHandler on_chunk,
      base::RepeatingCallback<bool()> admit,
      bool* admitted) {
    @autoreleasepool {
      NSURL* url = [NSURL URLWithString:base::SysUTF8ToNSString(outbound.url)];
      if (!url || !url.scheme) {
        return base::unexpected(std::string(kUnreachable));
      }
      NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
      request.HTTPMethod = base::SysUTF8ToNSString(outbound.method);
      request.timeoutInterval = budget_.InSecondsF();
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
      state->on_chunk = std::move(on_chunk);
      MagicanCredentialFetchDelegate* delegate =
          [[MagicanCredentialFetchDelegate alloc] initWithState:state];
      NSURLSessionConfiguration* config =
          [NSURLSessionConfiguration ephemeralSessionConfiguration];
      config.timeoutIntervalForRequest = budget_.InSecondsF();
      config.timeoutIntervalForResource = budget_.InSecondsF();
      config.HTTPShouldSetCookies = NO;
      config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
      config.URLCache = nil;
      if (direct_) {
        config.connectionProxyDictionary = @{
          (__bridge NSString*)kCFNetworkProxiesHTTPEnable : @NO,
          (__bridge NSString*)kCFNetworkProxiesHTTPSEnable : @NO,
          (__bridge NSString*)kCFNetworkProxiesSOCKSEnable : @NO,
          (__bridge NSString*)kCFNetworkProxiesProxyAutoConfigEnable : @NO,
          (__bridge NSString*)kCFNetworkProxiesProxyAutoDiscoveryEnable : @NO,
        };
      }
      config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
      NSOperationQueue* queue = [[NSOperationQueue alloc] init];
      queue.maxConcurrentOperationCount = 1;
      NSURLSession* session = [NSURLSession sessionWithConfiguration:config
                                                            delegate:delegate
                                                       delegateQueue:queue];
      NSURLSessionDataTask* task = [session dataTaskWithRequest:request];
      if (outbound.admit && !outbound.admit.Run()) {
        [task cancel];
        [session invalidateAndCancel];
        return base::unexpected(std::string(kUnreachable));
      }
      if (admitted) {
        if (!admit.Run()) {
          [task cancel];
          [session invalidateAndCancel];
          return base::unexpected(std::string(kUnreachable));
        }
        // The gate owns admission before resume: retirement racing here must
        // treat the operation as possibly written even if resume is delayed.
        *admitted = true;
      }
      [task resume];
      const bool signaled = state->done.TimedWait(budget_ + base::Seconds(5));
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

  const bool direct_;
  const base::TimeDelta budget_;
};

os::PermissionGrant MicrophoneGrant() {
  switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
    case AVAuthorizationStatusAuthorized:
      return os::PermissionGrant::kGranted;
    case AVAuthorizationStatusDenied:
    case AVAuthorizationStatusRestricted:
      return os::PermissionGrant::kMissing;
    case AVAuthorizationStatusNotDetermined:
    default:
      return os::PermissionGrant::kUnknown;
  }
}

os::PermissionGrant FullDiskGrantForPreflight(int code) {
  if (code == 0) {
    return os::PermissionGrant::kGranted;
  }
  if (code == 1) {
    return os::PermissionGrant::kMissing;
  }
  return os::PermissionGrant::kUnknown;
}

std::string PermissionWord(os::OsResult<os::PermissionGrant> grant) {
  switch (grant.value_or(os::PermissionGrant::kUnknown)) {
    case os::PermissionGrant::kGranted:
      return "granted";
    case os::PermissionGrant::kMissing:
      return "missing";
    case os::PermissionGrant::kUnknown:
      return "unknown";
  }

  NOTREACHED();
}

// Status only. TCCAccessPreflight does not open or stat a path, so it cannot
// follow MAGICIAN_IMESSAGE_DB_PATH into a Files and Folders prompt, and it
// does not open ~/Library/Messages/chat.db. 0 is granted and 1 is denied,
// matching the other TCC preflight services. Any other code, including a
// missing symbol, stays unknown. The call is a dlsym result, so indirect-call
// CFI would abort here instead of reporting unknown.
DISABLE_CFI_DLSYM os::PermissionGrant FullDiskGrant() {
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
    return os::PermissionGrant::kUnknown;
  }
  return FullDiskGrantForPreflight(
      fn(CFSTR("kTCCServiceSystemPolicyAllFiles"), nullptr));
}

class MacPermissionStatus final : public os::PermissionStatus {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<os::PermissionGrant> Read(
      os::PermissionKind kind) const override {
    using os::PermissionGrant;
    using os::PermissionKind;
    switch (kind) {
      case PermissionKind::kMicrophone:
        return MicrophoneGrant();
      case PermissionKind::kAccessibility:
        return os::BrowserAccessibilityControl().ReadTrust();
      case PermissionKind::kScreenRecording:
        return CGPreflightScreenCaptureAccess() ? PermissionGrant::kGranted
                                                : PermissionGrant::kMissing;
      case PermissionKind::kFullDiskAccess:
        return FullDiskGrant();
      default:
        return PermissionStatus::Read(kind);
    }
  }
};

class MacTccStatus : public TccStatusSource {
 public:
  TccStatuses Read() override {
    const MacPermissionStatus permissions;
    return TccStatuses{
        .microphone =
            PermissionWord(permissions.Read(os::PermissionKind::kMicrophone)),
        .accessibility = PermissionWord(
            permissions.Read(os::PermissionKind::kAccessibility)),
        .screen_recording = PermissionWord(
            permissions.Read(os::PermissionKind::kScreenRecording)),
        .full_disk_access = ReadMacFullDiskAccess(),
    };
  }
};

}  // namespace

std::string ReadMacFullDiskAccess() {
  return PermissionWord(
      MacPermissionStatus().Read(os::PermissionKind::kFullDiskAccess));
}

std::string FullDiskWordForPreflight(int code) {
  return PermissionWord(FullDiskGrantForPreflight(code));
}

namespace {

LAContext* AuthenticationContext(bool allow_ui) {
  LAContext* context = [[LAContext alloc] init];
  context.interactionNotAllowed = !allow_ui;
  return context;
}

// A quiet read that needs the ACL dialog must not become a silent miss.
// A prompted read that the user cancels is not success.
constexpr os::OsFailure kKeychainUnavailable{
    os::OsError::kUnavailable, "The desktop credential store is unavailable"};

os::OsFailure KeychainFailure(OSStatus status, bool allow_ui) {
  const bool needs_user = status == errSecInteractionNotAllowed ||
                          status == errSecAuthFailed ||
                          status == errSecUserCanceled;
  if (!allow_ui && needs_user) {
    return os::OsFailure{os::OsError::kAuthorizationRequired,
                         kAuthorizationRequired};
  }
  if (allow_ui &&
      (status == errSecUserCanceled || status == errSecAuthFailed)) {
    return os::OsFailure{os::OsError::kPermissionDenied,
                         "The keychain authorization was cancelled"};
  }
  if (status == errSecInteractionNotAllowed) {
    return os::OsFailure{os::OsError::kAuthorizationRequired,
                         kAuthorizationRequired};
  }
  return kKeychainUnavailable;
}

// Per-call UI attributes travel with the query. The process-global
// interaction flag stays alone: toggling it needs a lock that client
// certificate lookup also takes, and a prompt must not hold that lock.
// A prompt sets `PromptInFlight` before it waits. A quiet read sees
// that and returns without entering SecItemCopyMatching.
std::atomic<bool>& PromptInFlight() {
  static std::atomic<bool> in_flight{false};
  return in_flight;
}

bool PromptIsInFlight() {
  return PromptInFlight().load(std::memory_order_acquire);
}

// Arms the in-flight flag for a prompting copy. Quiet callers observe it
// and return without entering SecItemCopyMatching.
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

bool IsMacKeychainService(std::string_view service) {
  return IsNamedKeychainService(service) || service == kSyncKeyKeychainService;
}

// Test queries target one file Keychain without changing Security.framework's
// default Keychain. Copy the reference under the lock before dispatching.
struct TestKeychainOverride {
  base::Lock lock;
  base::apple::ScopedCFTypeRef<SecKeychainRef> keychain GUARDED_BY(lock);
};

TestKeychainOverride& TestKeychain() {
  static base::NoDestructor<TestKeychainOverride> test_keychain;
  return *test_keychain;
}

base::apple::ScopedCFTypeRef<SecKeychainRef> GetTestKeychain() {
  auto& test_keychain = TestKeychain();
  base::AutoLock lock(test_keychain.lock);
  return test_keychain.keychain;
}

os::OsResult<std::optional<std::string>> ReadKeychainItem(
    std::string_view service,
    std::string_view account,
    bool allow_ui) {
  if (!IsMacKeychainService(service) || account.empty()) {
    return base::unexpected(kKeychainUnavailable);
  }
  @autoreleasepool {
    NSMutableDictionary* query = [@{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecReturnData : @YES,
      (id)kSecMatchLimit : (id)kSecMatchLimitOne,
    } mutableCopy];
    if (const auto keychain = GetTestKeychain()) {
      query[(id)kSecMatchSearchList] = @[(__bridge id)keychain.get()];
    }
    query[(id)kSecUseAuthenticationContext] =
        AuthenticationContext(allow_ui);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    query[(id)kSecUseAuthenticationUI] =
        allow_ui ? (id)kSecUseAuthenticationUIAllow
                 : (id)kSecUseAuthenticationUIFail;
#pragma clang diagnostic pop
    // A dialog is already up. Do not wait for it and do not copy.
    // Contention is not an ACL refusal.
    if (!allow_ui && PromptIsInFlight()) {
      return base::unexpected(os::OsFailure{os::OsError::kBusy, kKeychainBusy});
    }
    // The flag is set before the prompting copy and cleared after it.
    // No Security.framework lock is held across that call.
    ScopedPromptInFlight prompt(allow_ui);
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
      return base::unexpected(KeychainFailure(status, allow_ui));
    }
    NSData* data = CFBridgingRelease(raw);
    const base::span<const uint8_t> bytes = base::apple::NSDataToSpan(data);
    if (bytes.size() > (service == kEdgeGatewayService
                            ? kMaxEdgeGatewayEncodedBytes
                            : kMaxStoredSecretBytes)) {
      return base::unexpected(kKeychainUnavailable);
    }
    return base::ok(std::optional<std::string>(
        std::string(base::as_string_view(base::as_chars(bytes)))));
  }
}

class MacCredentialStore final : public os::CredentialStore {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<std::optional<std::string>> Read(
      std::string_view service,
      std::string_view account) const override {
    return ReadKeychainItem(service, account, /*allow_ui=*/false);
  }
};

class MacCredentialMutation final : public os::CredentialStoreMutation {
 public:
  explicit MacCredentialMutation(bool allow_ui,
                                 bool missing_ok = false,
                                 bool replace_existing = true)
      : allow_ui_(allow_ui),
        missing_ok_(missing_ok),
        replace_existing_(replace_existing) {}

  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<std::optional<std::string>> AuthorizeRead(
      std::string_view service,
      std::string_view account) override {
    return ReadKeychainItem(service, account, /*allow_ui=*/true);
  }
  os::OsResult<void> Store(std::string_view service,
                           std::string_view account,
                           std::string_view secret) override;
  os::OsResult<void> Delete(std::string_view service,
                            std::string_view account) override;

 private:
  const bool allow_ui_;
  const bool missing_ok_;
  const bool replace_existing_;
};

std::atomic<uint64_t> g_engine_session_generation{2};

base::Lock& EngineSessionWriteLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

// The gate closes before SecItem changes and reopens with a new generation
// when the operation settles. The UI never acquires this writer lock.
// `AutoLock` is stack-only, so this guard stays on the stack too.
class ScopedEngineSessionWrite {
  STACK_ALLOCATED();

 public:
  explicit ScopedEngineSessionWrite(std::string_view service) {
    if (service == kEngineSessionService) {
      lock_.emplace(EngineSessionWriteLock());
      g_engine_session_generation.fetch_add(1, std::memory_order_release);
    }
  }

  ~ScopedEngineSessionWrite() {
    if (lock_) {
      g_engine_session_generation.fetch_add(1, std::memory_order_release);
    }
  }

 private:
  std::optional<base::AutoLock> lock_;
};

os::OsResult<void> MacCredentialMutation::Store(std::string_view service,
                                                std::string_view account,
                                                std::string_view secret) {
  if (!IsMacKeychainService(service) || account.empty() ||
      secret.size() > (service == kEdgeGatewayService
                           ? kMaxEdgeGatewayEncodedBytes
                           : kMaxStoredSecretBytes)) {
    return base::unexpected(kKeychainUnavailable);
  }
  ScopedEngineSessionWrite session_write(service);
  @autoreleasepool {
    LAContext* context = AuthenticationContext(allow_ui_);
    NSData* data = [NSData dataWithBytes:secret.data() length:secret.size()];
    NSMutableDictionary* query = [@{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecUseAuthenticationContext : context,
    } mutableCopy];
    NSMutableDictionary* add = [@{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecValueData : data,
      (id)kSecUseAuthenticationContext : context,
    } mutableCopy];
    if (const auto keychain = GetTestKeychain()) {
      query[(id)kSecMatchSearchList] = @[(__bridge id)keychain.get()];
      add[(id)kSecUseKeychain] = (__bridge id)keychain.get();
    }
    OSStatus status = SecItemAdd((__bridge CFDictionaryRef)add, nullptr);
    if (status == errSecDuplicateItem && replace_existing_) {
      NSDictionary* update = @{
        (id)kSecValueData : data,
      };
      status = SecItemUpdate((__bridge CFDictionaryRef)query,
                             (__bridge CFDictionaryRef)update);
    }
    if (status != errSecSuccess) {
      return base::unexpected(kKeychainUnavailable);
    }
    return {};
  }
}

os::OsResult<void> MacCredentialMutation::Delete(std::string_view service,
                                                 std::string_view account) {
  if (!IsMacKeychainService(service) || account.empty()) {
    return base::unexpected(kKeychainUnavailable);
  }
  ScopedEngineSessionWrite session_write(service);
  @autoreleasepool {
    LAContext* context = AuthenticationContext(allow_ui_);
    NSMutableDictionary* query = [@{
      (id)kSecClass : (id)kSecClassGenericPassword,
      (id)kSecAttrService : base::SysUTF8ToNSString(service),
      (id)kSecAttrAccount : base::SysUTF8ToNSString(account),
      (id)kSecUseAuthenticationContext : context,
    } mutableCopy];
    if (const auto keychain = GetTestKeychain()) {
      query[(id)kSecMatchSearchList] = @[(__bridge id)keychain.get()];
    }
    const OSStatus deleted = SecItemDelete((__bridge CFDictionaryRef)query);
    if (deleted != errSecSuccess &&
        !(missing_ok_ && deleted == errSecItemNotFound)) {
      return base::unexpected(kKeychainUnavailable);
    }
    return {};
  }
}

}  // namespace

void SetKeychainForTesting(SecKeychainRef keychain) {
  CHECK_IS_TEST();
  auto& test_keychain = TestKeychain();
  base::AutoLock lock(test_keychain.lock);
  test_keychain.keychain.reset(keychain, base::scoped_policy::RETAIN);
}

uint64_t EngineSessionGeneration() {
  const auto generation =
      g_engine_session_generation.load(std::memory_order_acquire);
  return (generation & 1u) == 0 ? generation : 0;
}

bool RunIfEngineSessionCurrent(uint64_t generation,
                               base::OnceCallback<bool()> commit) {
  base::AutoTryLock lock(EngineSessionWriteLock());
  if (!lock.is_acquired() || !generation ||
      EngineSessionGeneration() != generation)
    return false;
  return std::move(commit).Run();
}

base::expected<std::optional<std::string>, std::string> CopyGenericPassword(
    std::string_view service,
    std::string_view account,
    bool allow_ui) {
  auto result =
      allow_ui ? MacCredentialMutation(allow_ui).AuthorizeRead(service, account)
               : MacCredentialStore().Read(service, account);
  if (!result.has_value()) {
    return base::unexpected(std::string(result.error().detail));
  }
  return std::move(*result);
}

bool StoreGenericPassword(std::string_view service,
                          std::string_view account,
                          std::string_view secret,
                          bool allow_ui,
                          bool replace_existing) {
  return MacCredentialMutation(allow_ui, /*missing_ok=*/false, replace_existing)
      .Store(service, account, secret)
      .has_value();
}

bool DeleteGenericPassword(std::string_view service,
                           std::string_view account,
                           bool allow_ui,
                           bool missing_ok) {
  return MacCredentialMutation(allow_ui, missing_ok)
      .Delete(service, account)
      .has_value();
}

std::unique_ptr<SessionSource> CreateLoginKeychain() {
  return std::make_unique<LoginKeychain>();
}

std::unique_ptr<FetchTransport> CreateUrlSessionTransport() {
  return CreateUrlSessionTransport(/*direct=*/false);
}

std::unique_ptr<FetchTransport> CreateUrlSessionTransport(bool direct) {
  return std::make_unique<UrlSessionTransport>(direct);
}

std::unique_ptr<FetchTransport> CreateDirectLoopbackUrlSessionTransport() {
  return std::make_unique<UrlSessionTransport>(/*direct=*/true);
}

std::unique_ptr<FetchTransport> CreateDirectLoopbackUrlSessionTransport(
    base::TimeDelta budget) {
  return std::make_unique<UrlSessionTransport>(/*direct=*/true, budget);
}
std::unique_ptr<FetchTransport> CreateUrlSessionTransportForAssist() {
  return std::make_unique<UrlSessionTransport>(/*direct=*/false,
                                               base::Minutes(3));
}

std::unique_ptr<StreamingFetchTransport>
CreateUrlSessionStreamingTransportForAssist() {
  return std::make_unique<UrlSessionTransport>(/*direct=*/false,
                                               base::Minutes(3));
}

std::unique_ptr<FetchTransport> CreateUrlSessionTransportForBudget(
    base::TimeDelta budget) {
  if (budget <= base::TimeDelta()) {
    budget = base::Milliseconds(1500);
  }
  return std::make_unique<UrlSessionTransport>(/*direct=*/false, budget);
}

std::unique_ptr<TccStatusSource> CreateMacTccStatus() {
  return std::make_unique<MacTccStatus>();
}

}  // namespace magican::credential
