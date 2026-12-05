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
};

// Envelope E2 binds. `projection_json` is the exact byte string whose
// SHA-256 is `digest`. `revision` inside that JSON is what AllowsSaved
// compares; it is not required to equal the digest.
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

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_TYPES_H_
