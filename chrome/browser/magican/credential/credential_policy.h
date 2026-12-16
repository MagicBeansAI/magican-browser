// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_POLICY_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_POLICY_H_

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/types/expected.h"

namespace magican::credential {

// Caps from magician_http_request (magician_auth.rs:555-556) and the
// stored-session cap (storage.rs:115). The socket frame is larger than the
// body because the body is a JSON string.
inline constexpr size_t kMaxRequestBodyBytes = 2 * 1024 * 1024;
inline constexpr size_t kMaxResponseBodyBytes = 8 * 1024 * 1024;
inline constexpr size_t kMaxStoredSecretBytes = 32768;
// An escaped JSON representation of the bounded 16 KiB gateway header set.
inline constexpr size_t kMaxEdgeGatewayEncodedBytes = 104 * 1024;
inline constexpr size_t kMaxRequestFrameBytes = 6 * 1024 * 1024;
inline constexpr size_t kMaxResponseFrameBytes = 12 * 1024 * 1024;

// Login-keychain services named in out/P2-seam3-table.md. A read may use
// only these. The fetch path uses the first two. Edge, the macOS identity,
// and the Android owner anchor stay with their own commands.
inline constexpr char kEngineSessionService[] =
    "ai.magicbeans.magican.desktop.engine-session.v1";
inline constexpr char kSetupAdminService[] =
    "ai.magicbeans.magican.desktop.setup-admin.v1";
inline constexpr char kEdgeService[] = "ai.magicbeans.magican.desktop.edge";
inline constexpr char kEdgeGatewayService[] =
    "ai.magicbeans.magican.browser.edge.gateway.v1";
inline constexpr char kMacosIdentityService[] =
    "com.magicbeans.magician.app-macos-desktop-identity";
inline constexpr char kAndroidOwnerService[] =
    "com.magicbeans.magician.app-android-owner-anchor";
// The packaged Feed's per-profile engine session (startup_custody.cc).
inline constexpr char kFeedFirstSessionService[] =
    "ai.magicbeans.magican.browser.feed-first-session.v1";
// The packaged Feed's grant-sealing key (startup_exchange.cc).
inline constexpr char kFeedFirstCipherService[] =
    "ai.magicbeans.magican.feed-first-cipher.v1";

// Setup-admin header from onboarding.rs:25. The caller cannot set it.
inline constexpr char kSetupTokenHeader[] = "x-magician-setup-token";

// A quiet login-keychain read was refused because this process is not on
// the item's ACL. The fetch is not sent. Settings performs one prompted
// read per item; the secret is not returned.
inline constexpr char kAuthorizationRequired[] = "authorization_required";

// A quiet read arrived while a Settings prompt was already up. This is
// not an ACL refusal. The fetch is not sent. The caller retries.
inline constexpr char kKeychainBusy[] =
    "A keychain prompt is already in progress";

bool IsNamedKeychainService(std::string_view service);

// The byte cap of one stored item of `service`, or std::nullopt when the
// service is not a named keychain service. The Linux Secret Service store
// takes this as its allowlist (P7-linux L4); the macOS keychain code applies
// the same caps inline.
std::optional<size_t> StoredSecretLimit(std::string_view service);

// 64 lowercase hex characters. The engine-session account is
// `EngineKeychainAccount`. The setup-admin account is
// `SetupKeychainAccount`. The browser derives both from the origin.
// A client-supplied account is rejected. Edge accounts are
// `EdgeKeychainAccount` and are not this shape.
bool IsKeychainAccount(std::string_view account);

struct ApiOrigin;

// One-chunk BLAKE3, lowercase hex. Empty when `input` is longer than one
// chunk (1024 bytes): the caller treats that as a malformed request rather
// than a different hash.
std::string Blake3Hex(std::string_view input);

// Full unkeyed BLAKE3 for bounded durable documents and staged artifacts.
// Callers enforce their respective input byte ceilings before hashing.
std::string Blake3DocumentHex(std::string_view input);

// Streaming BLAKE3. The default constructor selects unkeyed mode. A full
// pending chunk is retained until the next update so FinalHex can distinguish a
// final chunk from a completed subtree.
class Blake3Hasher {
 public:
  Blake3Hasher();
  explicit Blake3Hasher(base::span<const uint8_t, 32> key);
  Blake3Hasher(const Blake3Hasher&) = delete;
  Blake3Hasher& operator=(const Blake3Hasher&) = delete;
  ~Blake3Hasher();

  void Update(base::span<const uint8_t> bytes);
  std::string FinalHex() const;

 private:
  void PushChunk();

  std::array<char, 1024> pending_ = {};
  std::array<uint32_t, 8> initial_chaining_;
  uint32_t mode_flags_ = 0;
  size_t pending_bytes_ = 0;
  uint64_t completed_chunks_ = 0;
  std::vector<std::array<uint32_t, 8>> parents_;
};

// Tauri engine-session origin: scheme, bracketed IPv6 host, and the port,
// including the scheme default. `https://notes.example` is
// `https://notes.example:443`.
std::string CanonicalEngineOrigin(const ApiOrigin& origin);

// 64 lowercase hex, or empty when the origin cannot be hashed.
std::string EngineKeychainAccount(const ApiOrigin& origin);

// Desktop setup-admin account: blake3 of the WHATWG origin
// (`CanonicalEdgeOrigin`, no `origin:` prefix). Default ports are omitted,
// which is `Url::origin().ascii_serialization()`. Empty when that
// serialization is empty or longer than one BLAKE3 chunk.
std::string SetupKeychainAccount(const ApiOrigin& origin);

// WHATWG origin serialization. Default ports are omitted.
// `https://notes.example:443` is `https://notes.example`.
std::string CanonicalEdgeOrigin(const ApiOrigin& origin);

// `origin:` plus the blake3 of `CanonicalEdgeOrigin`, or empty.
std::string EdgeKeychainAccount(const ApiOrigin& origin);

// Domain-separated account for one principal's Workspace pairing. Never
// takes a caller-supplied Keychain account or embeds the scope in its name.
std::string EdgeWorkspaceKeychainAccount(const ApiOrigin& origin,
                                         std::string_view principal,
                                         std::string_view workspace);

// scheme/host/port after ws→http and wss→https. http is only loopback.
// Compared by components, so a default port may be written or omitted.
struct ApiOrigin {
  std::string scheme;
  std::string host;
  int port = 0;

  bool operator==(const ApiOrigin&) const = default;
};

std::optional<ApiOrigin> ParseApiOrigin(std::string_view value);

// http(s)/ws(s), no userinfo, path starts with /api/magician/, and the
// URL's origin is `origin`.
bool IsTrustedApiUrl(std::string_view url, const ApiOrigin& origin);

bool IsAllowedMethod(std::string_view method);

// Caller headers are accept and content-type only, already lowercased.
bool IsAllowedCallerHeader(std::string_view name);

// Stored engine-session JSON. null or an empty token is a logout, not an
// error. The returned token is never logged by the caller.
base::expected<std::optional<std::string>, std::string> DecodeEngineSession(
    const ApiOrigin& origin,
    std::string_view encoded);

// Stored setup-admin JSON. An empty token is an error.
base::expected<std::string, std::string> DecodeSetupToken(
    const ApiOrigin& origin,
    std::string_view encoded);

enum class FrameStatus {
  kOk,
  kMalformed,
  kTooLarge,
  kTrailing,
};

struct CredentialFrame {
  FrameStatus status = FrameStatus::kMalformed;
  std::string_view payload;
};

// `bytes` is one connection's input, already read through EOF.
CredentialFrame ParseCredentialFrame(std::string_view bytes);

const char* FrameStatusText(FrameStatus status);

struct OutboundHttp {
  std::string method;
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  bool has_body = false;
  // Browser-owned admission, evaluated at the transport's last dispatch
  // boundary. A false result keeps the request off the wire.
  base::RepeatingCallback<bool()> admit = {};
};

struct InboundHttp {
  int status = 0;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
};

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_POLICY_H_
