// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_TYPES_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_TYPES_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "base/unguessable_token.h"

namespace magican::startup {

inline constexpr int kStartupProtocol = 1;
inline constexpr int kProjectionSchema = 1;
inline constexpr size_t kMaxProjectionBytes = 128 * 1024;
inline constexpr size_t kMaxFeedCards = 20;
inline constexpr size_t kMaxDropCards = 20;
inline constexpr size_t kMaxConversations = 30;
inline constexpr size_t kMaxCrew = 30;
inline constexpr size_t kMaxLabelChars = 512;
inline constexpr size_t kMaxStatusChars = 80;

// A generic "encryption is available" result is not a kind. POSIX v10,
// DPAPI, Secret Portal, a mock, a locked key and a missing key do not
// qualify. macOS Keychain and Linux Secret Service or KWallet do.
enum class KeyKind {
  kMissing,
  kLocked,
  kPosixFallback,
  kDpapi,
  kSecretPortal,
  kMock,
  kKeychain,
  kSecretService,
  kKWallet,
};

struct KeyStatus {
  KeyKind kind = KeyKind::kMissing;
  std::string key_id;

  bool operator==(const KeyStatus&) const = default;
};

bool KeyQualifies(KeyKind kind);

enum class RecoveryState {
  kUnknown,
  kStarting,
  kAlive,
  kRecovering,
  kExhausted,
  kStopped,
};

enum class DisplayMode { kWork, kLite };

struct Scope {
  std::string principal;
  std::string workspace;

  bool operator==(const Scope&) const = default;
};

struct Card {
  std::string id;
  std::string title;
  std::string status;
  std::string author;
  std::string preview;
};

struct Conversation {
  std::string id;
  std::string title;
};

struct CrewMember {
  std::string id;
  std::string name;
  std::optional<double> last_seen;
  bool online = false;
};

// Display fields only. Extra JSON members are dropped and never published.
struct Projection {
  std::string revision;
  std::vector<Card> feed;
  std::vector<Card> drops;
  std::vector<Conversation> conversations;
  std::vector<CrewMember> crew;
  std::optional<double> saved_at;
  std::string owner_name;
};

// The document the browser observed. The session does not include content
// types; the document service fills this and then drops its content objects.
struct StartupDocument {
  uintptr_t profile_key = 0;
  bool off_the_record = false;
  bool primary_main_frame = false;
  bool visible = false;
  int64_t navigation_id = 0;
  std::string origin;
  std::string path;
  std::string query;
  // Exact native Workspace-window session identity. Never renderer supplied.
  std::optional<base::UnguessableToken> workspace_window_key;
  std::optional<Scope> workspace_scope;
  bool native_left_loom = false;
  // The window's composer replies to this page's asks, so the page hides its
  // own input.
  bool native_composer = false;
};

// Envelope E2 binds. `projection_json` is the exact byte string whose
// SHA-256 is `digest`. `revision` inside that JSON is what AllowsSaved
// compares; it is not required to equal the digest.
// `key_id` is the browser cipher id from the wire. AcceptGrant compares
// it to the qualified cipher and does not replace it. `engine_key_id` is
// the engine HMAC key id. B1 stores `mac` and does not recompute it.
struct GrantEnvelope {
  std::string process_nonce;
  std::string installation_id;
  std::string profile_nonce;
  Scope scope;
  std::string engine_session_generation;
  uint64_t epoch = 0;
  std::string digest;
  int schema = 0;
  base::Time expiry;
  std::string projection_json;
  std::string key_id;
  std::string engine_key_id;
  std::string mac;
  std::string boot_id;
};

enum class GrantBodyKind { kMalformed, kWithheld, kGrant };

struct GrantBody {
  GrantBodyKind kind = GrantBodyKind::kMalformed;
  GrantEnvelope envelope;
};

// One committed document and one queued request. `source` is the engine
// accept source: origin, path, and a query when the document has one.
// The claim JSON does not send `source`, the intent text, or `lease`.
// `approvalProof` is the browser queue lease. A missing field is empty.
// The noted reply does not echo it. `approval_token` is not this proof.
struct DocumentClaim {
  std::string source;
  std::string origin;
  std::string path;
  std::string query;
  std::string navigation_id;
  std::string process_nonce;
  std::string profile_nonce;
  std::string principal;
  std::string workspace;
  std::string request_id;
  std::string operation;
  std::string intent_digest;
  std::string approval_proof;
};

std::optional<RecoveryState> ParseRecoveryState(std::string_view value);
std::string_view RecoveryStateWire(RecoveryState state);
std::string_view DisplayModeWire(DisplayMode mode);

bool IsValidScope(const Scope& scope);
std::optional<Projection> ParseProjection(std::string_view json);
std::string DigestHex(std::string_view bytes);

// Packaged origin, or a dev loopback when `allow_dev` is set. Not a suffix
// match, so chrome-untrusted://magican-app.evil fails.
bool IsStartupSurface(const StartupDocument& document, bool allow_dev);
// Surface plus /home or /feed and none of the blocked query keys.
bool IsFeedFirstDocument(const StartupDocument& document, bool allow_dev);

// What Read may return. kSession is the full startup context. kReservation
// is only the window's Left Loom bit. kDenied is an empty string.
enum class FeedReadKind { kDenied, kReservation, kSession };

FeedReadKind ClassifyFeedRead(const StartupDocument& document, bool allow_dev);

// Window presentation only. No scope, grant, or saved projection.
std::string LoomReservationJson(bool reserved, bool native_composer = false);

// The grant object, or the HTTP body `{"grant": ...}`. A JSON null grant
// is withheld. Disagreeing camelCase and snake_case values are malformed.
GrantBody ParseGrantBody(std::string_view json);
// `retire_authority` and `retired_navigation_id` are omitted when they
// would not change the engine. Absence of the navigation id deletes nothing.
std::string GrantRequestBody(
    uint64_t epoch,
    std::string_view profile_nonce,
    std::string_view process_nonce,
    std::string_view key_id,
    bool retire_authority = false,
    std::optional<int64_t> retired_navigation_id = std::nullopt);

// Null unless this is a primary main frame on /home, /feed, or /drops,
// the operation is do, teach, or drop, and both nonces are tokens of
// 16..=128 characters. `/drops` is a claim surface only. `intent_text`
// is hashed and not copied onto the wire.
std::optional<DocumentClaim> MintDocumentClaim(const StartupDocument& document,
                                               bool allow_dev,
                                               std::string_view principal,
                                               std::string_view workspace,
                                               std::string_view process_nonce,
                                               std::string_view profile_nonce,
                                               std::string_view request_id,
                                               std::string_view operation,
                                               std::string_view intent_text);
std::string DocumentClaimJson(const DocumentClaim& claim);
bool DocumentClaimMatches(const DocumentClaim& claim,
                          std::string_view operation,
                          std::string_view intent_text,
                          std::string_view source,
                          std::string_view request_id);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_TYPES_H_
