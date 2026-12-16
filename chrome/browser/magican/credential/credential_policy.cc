// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_policy.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <vector>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/values.h"
#include "crypto/secure_util.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::credential {

namespace {

constexpr char kInvalidSession[] = "The saved desktop session is invalid";
constexpr char kWrongSession[] =
    "The saved desktop session belongs to a different server";
constexpr char kInvalidToken[] = "The desktop session token is invalid";
constexpr char kInvalidSetup[] = "The saved Desktop setup credential is invalid";
constexpr char kWrongSetup[] =
    "The saved Desktop setup credential belongs to another server";
constexpr char kMalformedFrame[] = "credential request is malformed";
constexpr char kTooLargeFrame[] = "credential request is too large";
constexpr char kTrailingFrame[] = "trailing bytes after the credential frame";

bool IsGraphicAscii(std::string_view value) {
  for (unsigned char c : value) {
    if (c <= 0x20 || c >= 0x7f) {
      return false;
    }
  }
  return true;
}

bool HasControlByte(std::string_view value) {
  if (!base::IsStringUTF8(value)) {
    return true;
  }
  for (unsigned char c : value) {
    if (c < 0x20 || c == 0x7f) {
      return true;
    }
  }
  return false;
}

constexpr size_t kBlake3ChunkBytes = 1024;
constexpr size_t kBlake3BlockBytes = 64;
constexpr uint32_t kBlake3ChunkStart = 1;
constexpr uint32_t kBlake3ChunkEnd = 2;
constexpr uint32_t kBlake3Parent = 4;
constexpr uint32_t kBlake3Root = 8;
constexpr uint32_t kBlake3KeyedHash = 16;

constexpr std::array<uint32_t, 8> kBlake3Iv = {
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
    0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19,
};

constexpr std::array<int, 16> kBlake3MessagePermutation = {
    2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

uint32_t Rotr(uint32_t value, int bits) {
  return (value >> bits) | (value << (32 - bits));
}

void Blake3Mix(base::span<uint32_t, 16> state,
               size_t a,
               size_t b,
               size_t c,
               size_t d,
               uint32_t mx,
               uint32_t my) {
  state[a] = state[a] + state[b] + mx;
  state[d] = Rotr(state[d] ^ state[a], 16);
  state[c] = state[c] + state[d];
  state[b] = Rotr(state[b] ^ state[c], 12);
  state[a] = state[a] + state[b] + my;
  state[d] = Rotr(state[d] ^ state[a], 8);
  state[c] = state[c] + state[d];
  state[b] = Rotr(state[b] ^ state[c], 7);
}

void Blake3Compress(base::span<uint32_t, 8> chaining,
                    base::span<const uint8_t, 64> block,
                    uint32_t block_len,
                    uint64_t counter,
                    uint32_t flags) {
  std::array<uint32_t, 16> words = {};
  const auto word_span = base::span(words);
  for (size_t i = 0; i < 16; ++i) {
    std::array<uint8_t, 4> encoded = {};
    base::span(encoded).copy_from(block.subspan(i * 4, 4u));
    word_span[i] = base::U32FromLittleEndian(encoded);
  }
  std::array<uint32_t, 16> state = {};
  const auto state_span = base::span(state);
  const auto iv = base::span(kBlake3Iv);
  for (size_t i = 0; i < 8; ++i) {
    state_span[i] = chaining[i];
    state_span[i + 8] = iv[i];
  }
  state_span[12] = static_cast<uint32_t>(counter);
  state_span[13] = static_cast<uint32_t>(counter >> 32);
  state_span[14] = block_len;
  state_span[15] = flags;
  for (int round = 0; round < 7; ++round) {
    Blake3Mix(state, 0, 4, 8, 12, word_span[0], word_span[1]);
    Blake3Mix(state, 1, 5, 9, 13, word_span[2], word_span[3]);
    Blake3Mix(state, 2, 6, 10, 14, word_span[4], word_span[5]);
    Blake3Mix(state, 3, 7, 11, 15, word_span[6], word_span[7]);
    Blake3Mix(state, 0, 5, 10, 15, word_span[8], word_span[9]);
    Blake3Mix(state, 1, 6, 11, 12, word_span[10], word_span[11]);
    Blake3Mix(state, 2, 7, 8, 13, word_span[12], word_span[13]);
    Blake3Mix(state, 3, 4, 9, 14, word_span[14], word_span[15]);
    std::array<uint32_t, 16> permuted = {};
    const auto permuted_span = base::span(permuted);
    const auto permutation = base::span(kBlake3MessagePermutation);
    for (size_t i = 0; i < 16; ++i) {
      permuted_span[i] = word_span[static_cast<size_t>(permutation[i])];
    }
    words = permuted;
  }
  for (size_t i = 0; i < 8; ++i) {
    state_span[i] ^= state_span[i + 8];
    chaining[i] = state_span[i];
  }
}

using Blake3ChainingValue = std::array<uint32_t, 8>;

struct Blake3Output {
  Blake3ChainingValue chaining;
  std::array<uint8_t, kBlake3BlockBytes> block = {};
  uint64_t counter = 0;
  uint32_t length = 0;
  uint32_t flags = 0;

  Blake3ChainingValue ChainingValue() const {
    auto value = chaining;
    Blake3Compress(value, block, length, counter, flags);
    return value;
  }

  std::string RootHex() const {
    auto value = chaining;
    // The first output block uses output counter zero, including for a
    // multi-chunk tree. ROOT is applied only here.
    Blake3Compress(value, block, length, 0, flags | kBlake3Root);
    std::array<uint8_t, 32> bytes = {};
    for (size_t i = 0; i < value.size(); ++i) {
      const auto encoded = base::U32ToLittleEndian(base::span(value)[i]);
      base::span(bytes).subspan(i * 4, 4u).copy_from(encoded);
    }
    return base::HexEncodeLower(bytes);
  }
};

Blake3Output Blake3ChunkOutput(std::string_view input,
                               uint64_t chunk,
                               const Blake3ChainingValue& initial_chaining,
                               uint32_t mode_flags) {
  Blake3Output output{.chaining = initial_chaining};
  output.counter = chunk;
  output.flags = mode_flags | kBlake3ChunkStart;
  while (input.size() > kBlake3BlockBytes) {
    Blake3Compress(output.chaining,
                   base::as_bytes(base::span(input).first<kBlake3BlockBytes>()),
                   kBlake3BlockBytes, chunk, output.flags);
    input.remove_prefix(kBlake3BlockBytes);
    output.flags = mode_flags;
  }
  output.length = static_cast<uint32_t>(input.size());
  output.flags |= kBlake3ChunkEnd;
  base::span(output.block)
      .first(input.size())
      .copy_from(base::as_bytes(base::span(input)));
  return output;
}

Blake3Output Blake3ParentOutput(const Blake3ChainingValue& left,
                                const Blake3ChainingValue& right,
                                const Blake3ChainingValue& initial_chaining,
                                uint32_t mode_flags) {
  Blake3Output output{.chaining = initial_chaining};
  output.flags = mode_flags | kBlake3Parent;
  output.length = kBlake3BlockBytes;
  for (size_t i = 0; i < left.size(); ++i) {
    base::span(output.block)
        .subspan(i * 4, 4u)
        .copy_from(base::U32ToLittleEndian(base::span(left)[i]));
    base::span(output.block)
        .subspan(32 + i * 4, 4u)
        .copy_from(base::U32ToLittleEndian(base::span(right)[i]));
  }
  return output;
}

bool OriginMatches(const ApiOrigin& expected, std::string_view stored) {
  const std::optional<ApiOrigin> parsed = ParseApiOrigin(stored);
  return parsed && *parsed == expected;
}

base::expected<base::DictValue, std::string> ParseStored(
    std::string_view encoded) {
  if (encoded.size() > kMaxStoredSecretBytes) {
    return base::unexpected(std::string(kInvalidSession));
  }
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(encoded, base::JSON_PARSE_RFC);
  if (!dict) {
    return base::unexpected(std::string(kInvalidSession));
  }
  for (const auto [key, value] : *dict) {
    (void)value;
    if (key != "version" && key != "origin" && key != "token") {
      return base::unexpected(std::string(kInvalidSession));
    }
  }
  const base::Value* version = dict->Find("version");
  const base::Value* origin = dict->Find("origin");
  if (!version || !version->is_int() || version->GetInt() != 1 || !origin ||
      !origin->is_string()) {
    return base::unexpected(std::string(kInvalidSession));
  }
  return std::move(*dict);
}

}  // namespace

bool IsNamedKeychainService(std::string_view service) {
  return service == kEngineSessionService || service == kSetupAdminService ||
         service == kEdgeService || service == kEdgeGatewayService ||
         service == kMacosIdentityService || service == kAndroidOwnerService ||
         service == kFeedFirstSessionService ||
         service == kFeedFirstCipherService;
}

std::optional<size_t> StoredSecretLimit(std::string_view service) {
  if (!IsNamedKeychainService(service)) {
    return std::nullopt;
  }
  return service == kEdgeGatewayService ? kMaxEdgeGatewayEncodedBytes
                                        : kMaxStoredSecretBytes;
}

bool IsKeychainAccount(std::string_view account) {
  if (account.size() != 64) {
    return false;
  }
  for (unsigned char c : account) {
    const bool digit = c >= '0' && c <= '9';
    const bool hex = c >= 'a' && c <= 'f';
    if (!digit && !hex) {
      return false;
    }
  }
  return true;
}

std::string Blake3Hex(std::string_view input) {
  if (input.size() > kBlake3ChunkBytes) {
    return {};
  }
  return Blake3ChunkOutput(input, 0, kBlake3Iv, 0).RootHex();
}

std::string Blake3DocumentHex(std::string_view input) {
  Blake3Hasher hasher;
  hasher.Update(base::as_byte_span(input));
  return hasher.FinalHex();
}

Blake3Hasher::Blake3Hasher() : initial_chaining_(kBlake3Iv) {}

Blake3Hasher::Blake3Hasher(base::span<const uint8_t, 32> key)
    : mode_flags_(kBlake3KeyedHash) {
  auto chaining = base::span(initial_chaining_);
  for (size_t index = 0; index < chaining.size(); ++index) {
    chaining[index] =
        base::U32FromLittleEndian(key.subspan(index * 4, 4u).first<4>());
  }
}

Blake3Hasher::~Blake3Hasher() {
  if (mode_flags_ == kBlake3KeyedHash) {
    crypto::SecureZeroBuffer(base::as_writable_byte_span(initial_chaining_));
    crypto::SecureZeroBuffer(base::as_writable_byte_span(pending_));
    crypto::SecureZeroBuffer(base::as_writable_byte_span(parents_));
  }
}

void Blake3Hasher::PushChunk() {
  auto value =
      Blake3ChunkOutput(base::as_string_view(pending_), completed_chunks_,
                        initial_chaining_, mode_flags_)
          .ChainingValue();
  ++completed_chunks_;
  pending_bytes_ = 0;
  // Merge every complete subtree ending in this chunk before pushing it.
  for (uint64_t count = completed_chunks_; (count & 1) == 0; count >>= 1) {
    value = Blake3ParentOutput(parents_.back(), value, initial_chaining_,
                               mode_flags_)
                .ChainingValue();
    parents_.pop_back();
  }
  parents_.push_back(value);
}

void Blake3Hasher::Update(base::span<const uint8_t> bytes) {
  while (!bytes.empty()) {
    if (pending_bytes_ == pending_.size()) {
      PushChunk();
    }
    const auto count = std::min(bytes.size(), pending_.size() - pending_bytes_);
    base::as_writable_bytes(base::span(pending_))
        .subspan(pending_bytes_, count)
        .copy_from(bytes.first(count));
    bytes = bytes.subspan(count);
    pending_bytes_ += count;
  }
}

std::string Blake3Hasher::FinalHex() const {
  auto output = Blake3ChunkOutput(
      base::as_string_view(base::span(pending_).first(pending_bytes_)),
      completed_chunks_, initial_chaining_, mode_flags_);
  for (auto parent = parents_.rbegin(); parent != parents_.rend(); ++parent) {
    output = Blake3ParentOutput(*parent, output.ChainingValue(),
                                initial_chaining_, mode_flags_);
  }
  return output.RootHex();
}

std::string CanonicalEngineOrigin(const ApiOrigin& origin) {
  std::string host = origin.host;
  if (host.find(':') != std::string::npos) {
    host = "[" + host + "]";
  }
  return origin.scheme + "://" + host + ":" + base::NumberToString(origin.port);
}

std::string EngineKeychainAccount(const ApiOrigin& origin) {
  return Blake3Hex(CanonicalEngineOrigin(origin));
}

std::string SetupKeychainAccount(const ApiOrigin& origin) {
  const std::string serialized = CanonicalEdgeOrigin(origin);
  if (serialized.empty()) {
    return std::string();
  }
  return Blake3Hex(serialized);
}

std::string CanonicalEdgeOrigin(const ApiOrigin& origin) {
  const std::string spec = CanonicalEngineOrigin(origin);
  const GURL url{std::string_view(spec)};
  if (!url.is_valid()) {
    return std::string();
  }
  return url::Origin::Create(url).Serialize();
}

std::string EdgeKeychainAccount(const ApiOrigin& origin) {
  const std::string digest = Blake3Hex(CanonicalEdgeOrigin(origin));
  if (digest.empty()) {
    return std::string();
  }
  return "origin:" + digest;
}

std::string EdgeWorkspaceKeychainAccount(const ApiOrigin& origin,
                                         std::string_view principal,
                                         std::string_view workspace) {
  const auto canonical = CanonicalEdgeOrigin(origin);
  if (canonical.empty() || principal.empty() || principal.size() > 160 ||
      workspace.empty() || workspace.size() > 160 ||
      HasControlByte(principal) || HasControlByte(workspace)) {
    return {};
  }
  // Length prefixes prevent different scope tuples from sharing an account.
  const auto input = std::string("magican:edge:workspace-account:v1:") +
                     std::to_string(canonical.size()) + ":" + canonical +
                     std::to_string(principal.size()) + ":" + std::string(principal) +
                     std::to_string(workspace.size()) + ":" + std::string(workspace);
  const auto digest = Blake3Hex(input);
  return digest.empty() ? std::string() : "workspace:" + digest;
}

std::optional<ApiOrigin> ParseApiOrigin(std::string_view value) {
  if (value.empty() || value.size() > 2048) {
    return std::nullopt;
  }
  // Brace initialization. `const GURL url(std::string_view(value));` is a
  // function declaration, and this core target has to compile.
  const GURL url{std::string_view(value)};
  if (!url.is_valid() || !url.has_host() || url.host().empty()) {
    return std::nullopt;
  }
  std::string scheme(url.scheme());
  if (scheme == "ws") {
    scheme = "http";
  } else if (scheme == "wss") {
    scheme = "https";
  }
  if (scheme != "http" && scheme != "https") {
    return std::nullopt;
  }
  if (!url.username().empty() || !url.password().empty()) {
    return std::nullopt;
  }
  // host() keeps the brackets around an IPv6 literal. Desktop compares the
  // unbracketed form, and so does the loopback allowlist below.
  const std::string host(url.HostNoBracketsPiece());
  if (scheme == "http" && host != "127.0.0.1" && host != "localhost" &&
      host != "::1") {
    return std::nullopt;
  }
  const int port = url.EffectiveIntPort();
  if (port <= 0 || port > 65535) {
    return std::nullopt;
  }
  return ApiOrigin{std::move(scheme), host, port};
}

bool IsTrustedApiUrl(std::string_view url, const ApiOrigin& origin) {
  if (url.empty() || url.size() > 8192) {
    return false;
  }
  const GURL parsed{std::string_view(url)};
  if (!parsed.is_valid()) {
    return false;
  }
  const std::string scheme(parsed.scheme());
  if (scheme != "http" && scheme != "https" && scheme != "ws" &&
      scheme != "wss") {
    return false;
  }
  if (!parsed.username().empty() || !parsed.password().empty()) {
    return false;
  }
  if (!base::StartsWith(parsed.path(), "/api/magician/")) {
    return false;
  }
  const std::optional<ApiOrigin> got = ParseApiOrigin(parsed.spec());
  return got && *got == origin;
}

bool IsAllowedMethod(std::string_view method) {
  return method == "GET" || method == "POST" || method == "PUT" ||
         method == "PATCH" || method == "DELETE";
}

bool IsAllowedCallerHeader(std::string_view name) {
  return name == "accept" || name == "content-type";
}

base::expected<std::optional<std::string>, std::string> DecodeEngineSession(
    const ApiOrigin& origin,
    std::string_view encoded) {
  base::expected<base::DictValue, std::string> stored = ParseStored(encoded);
  if (!stored.has_value()) {
    return base::unexpected(stored.error());
  }
  const std::string* stored_origin = stored->FindString("origin");
  if (!stored_origin || !OriginMatches(origin, *stored_origin)) {
    return base::unexpected(std::string(kWrongSession));
  }
  const base::Value* token = stored->Find("token");
  if (!token || token->is_none()) {
    return std::optional<std::string>();
  }
  if (!token->is_string()) {
    return base::unexpected(std::string(kInvalidSession));
  }
  std::string value(
      base::TrimWhitespaceASCII(token->GetString(), base::TRIM_ALL));
  if (value.empty()) {
    return std::optional<std::string>();
  }
  if (value.size() > 16384 || !IsGraphicAscii(value)) {
    return base::unexpected(std::string(kInvalidToken));
  }
  return base::ok(std::optional(std::move(value)));
}

base::expected<std::string, std::string> DecodeSetupToken(
    const ApiOrigin& origin,
    std::string_view encoded) {
  if (encoded.size() > kMaxStoredSecretBytes) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  base::expected<base::DictValue, std::string> stored = ParseStored(encoded);
  if (!stored.has_value()) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  const std::string* stored_origin = stored->FindString("origin");
  if (!stored_origin || !OriginMatches(origin, *stored_origin)) {
    return base::unexpected(std::string(kWrongSetup));
  }
  const base::Value* token = stored->Find("token");
  if (!token || !token->is_string()) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  std::string value(
      base::TrimWhitespaceASCII(token->GetString(), base::TRIM_ALL));
  if (value.empty() || value.size() > 8192 || HasControlByte(value)) {
    return base::unexpected(std::string(kInvalidSetup));
  }
  return base::ok(std::move(value));
}

CredentialFrame ParseCredentialFrame(std::string_view bytes) {
  CredentialFrame frame;
  if (bytes.size() < sizeof(uint32_t)) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  const uint32_t length =
      static_cast<uint32_t>(static_cast<unsigned char>(bytes[0])) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[1])) << 8) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[2])) << 16) |
      (static_cast<uint32_t>(static_cast<unsigned char>(bytes[3])) << 24);
  if (length > kMaxRequestFrameBytes) {
    frame.status = FrameStatus::kTooLarge;
    return frame;
  }
  if (bytes.size() < sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kMalformed;
    return frame;
  }
  if (bytes.size() != sizeof(uint32_t) + length) {
    frame.status = FrameStatus::kTrailing;
    return frame;
  }
  frame.status = FrameStatus::kOk;
  frame.payload = bytes.substr(sizeof(uint32_t), length);
  return frame;
}

const char* FrameStatusText(FrameStatus status) {
  switch (status) {
    case FrameStatus::kOk:
      return "";
    case FrameStatus::kMalformed:
      return kMalformedFrame;
    case FrameStatus::kTooLarge:
      return kTooLargeFrame;
    case FrameStatus::kTrailing:
      return kTrailingFrame;
  }
  return kMalformedFrame;
}

}  // namespace magican::credential
