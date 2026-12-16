// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_REQUEST_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_REQUEST_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::credential {

// One named login-keychain item. The blob is the stored JSON, not a token
// the caller may print. `nullopt` is a missing item. An error string never
// contains the blob.
class SessionSource {
 public:
  virtual ~SessionSource() = default;
  // Quiet read. Does not prompt. `kAuthorizationRequired` means the item's
  // ACL does not include this process.
  virtual base::expected<std::optional<std::string>, std::string> Read(
      std::string_view service,
      std::string_view account) = 0;
  // One explicit Settings read. May show one keychain dialog. The caller
  // wipes the blob and does not put it on the reply.
  virtual base::expected<std::optional<std::string>, std::string> Authorize(
      std::string_view service,
      std::string_view account) = 0;
};

// Whether a guarded request crossed its transport admission boundary. A
// missing response after admission is uncertain: the peer may have written.
enum class GuardedSendState { kNotSent, kMayHaveWritten };
struct GuardedSendResult {
  GuardedSendState state = GuardedSendState::kNotSent;
  std::optional<InboundHttp> response;
};

// Performs one HTTP request. Does not follow redirects. Does not log the
// request or the response.
class FetchTransport {
 public:
  virtual ~FetchTransport() = default;
  virtual base::expected<InboundHttp, std::string> Send(
      const OutboundHttp& request) = 0;
  // The callback is invoked at the transport's send boundary. Implementations
  // that cannot enforce it must decline the request without sending.
  virtual GuardedSendResult SendWithAdmission(
      const OutboundHttp& request, base::RepeatingCallback<bool()> admit) {
    return {};
  }
};

// Streaming counterpart for callers that need to consume a response while it
// arrives. Return false from the chunk callback to cancel the request.
using ResponseChunkHandler =
    base::RepeatingCallback<bool(std::string_view chunk)>;
class StreamingFetchTransport {
 public:
  virtual ~StreamingFetchTransport() = default;
  virtual base::expected<InboundHttp, std::string> SendStreaming(
      const OutboundHttp& request,
      ResponseChunkHandler on_chunk) = 0;
};

// Status words are "granted", "missing", or "unknown". This read does not
// prompt. Input Monitoring and Automation stay on Tauri because those probes
// can prompt. Speech stays with the helper.
struct TccStatuses {
  std::string microphone = "unknown";
  std::string accessibility = "unknown";
  std::string screen_recording = "unknown";
  std::string full_disk_access = "unknown";
};

class TccStatusSource {
 public:
  virtual ~TccStatusSource() = default;
  virtual TccStatuses Read() = 0;
};

enum class AppsOwnerOperation {
  kMacosPairingPropose,
  kMacosPairingAttest,
  kMacosPairingStatus,
  kMacosPairingRevoke,
  kMacosPairingFinalize,
  kAndroidOwnerStatus,
  kMacosAction,
  kMacosCancel,
  kMacosStatus,
  kMacosStop,
};

struct AppsOwnerReply {
  int status;
  std::string body_json;
};

struct AppsOwnerRequest {
  AppsOwnerOperation operation;
  std::string body;
};

// The transport supplies a live-verified Apps peer and the credential
// listener's wake descriptor. The owner validates every request and permit, and
// can receive a cancellation concurrently with the action it targets.
using AppsOwnerHandler = base::RepeatingCallback<
    AppsOwnerReply(AppsOwnerOperation, std::string_view, int)>;

inline constexpr size_t kMaxAppsOwnerRequestBody = 256 * 1024;
inline constexpr size_t kMaxAppsOwnerResponseBody = 32 * 1024 * 1024 + 4 * 1024;
inline constexpr size_t kMaxAppsOwnerResponseFrame =
    kMaxAppsOwnerResponseBody + 64;

std::optional<AppsOwnerRequest> ParseAppsOwnerRequest(base::DictValue request);
std::string EncodeAppsOwnerReply(const AppsOwnerReply& reply);
std::string HandleCredentialRequest(const base::DictValue& request,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    TccStatusSource& tcc);

// One JSON payload, already unframed. The browser reads the engine session
// and the setup token from the login keychain. The payload must not carry
// either secret or a client-chosen account. The returned JSON does not carry
// the bearer or the setup token unless the upstream body itself does.
std::string HandleCredentialPayload(std::string_view payload,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    TccStatusSource& tcc);

// In-process page fetch. `selected` is the browser's selected engine.
// A non-loopback engine is not fetched; the caller keeps the Desktop
// command until P2-08. The URL must stay on `selected`. The setup-token
// family is refused, including a percent-encoded slash or a dot segment.
// A redirect is an error and is not followed. 304 is not a redirect.
// The signed socket does not use this entry, so native callers still
// reach those paths.
std::string HandlePageBrokerFetch(const base::DictValue& request,
                                  const ApiOrigin& selected,
                                  SessionSource& sessions,
                                  FetchTransport& transport);

// The typed Android owner bridge may send a complete signed authority
// snapshot. The renderer-controlled page broker retains its smaller ceiling.
inline constexpr size_t kMaxAndroidOwnerBodyBytes = 2304 * 1024;
base::expected<InboundHttp, std::string> FetchAndroidOwner(
    const ApiOrigin& selected,
    std::string_view route,
    std::string signed_request,
    SessionSource& sessions,
    FetchTransport& transport);

// A checked native enrollment reply, or the verified literal host for
// ordinary HTTP login to a selected localhost origin. Without a pin, only
// an already literal loopback origin can use HTTP login.
struct LocalEnrollmentResult {
  std::optional<std::string> reply;
  std::string verified_http_host;
};
using LocalEnrollmentTransport =
    base::OnceCallback<base::expected<LocalEnrollmentResult, std::string>(
        std::string_view)>;
std::string HandleLocalEngineSignIn(
    const ApiOrigin& selected,
    std::string body,
    SessionSource& sessions,
    FetchTransport& transport,
    LocalEnrollmentTransport local_enrollment = {});

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_REQUEST_H_
