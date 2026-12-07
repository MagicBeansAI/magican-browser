// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/image_update.h"

#include <stdint.h>

#include <algorithm>
#include <initializer_list>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/runtime/app_update.h"
#include "crypto/hash.h"
#include "net/base/url_util.h"
#include "url/url_constants.h"

namespace magican::runtime {
namespace {

constexpr std::string_view kSha256Prefix = "sha256:";

std::optional<base::Value> ParseJson(std::string_view json) {
  return base::JSONReader::Read(json, base::JSON_PARSE_RFC);
}

// find_repo_digest (apple.rs:561-580).
std::optional<std::string> FindRepoDigest(const base::Value& value) {
  if (value.is_list()) {
    for (const base::Value& item : value.GetList()) {
      if (std::optional<std::string> digest = FindRepoDigest(item)) {
        return digest;
      }
    }
    return std::nullopt;
  }
  if (!value.is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& map = value.GetDict();
  for (std::string_view key : {"repoDigests", "RepoDigests"}) {
    const base::ListValue* items = map.FindList(key);
    if (!items) {
      continue;
    }
    for (const base::Value& item : *items) {
      if (!item.is_string()) {
        continue;
      }
      const std::string& entry = item.GetString();
      const size_t at = entry.rfind('@');
      if (at != std::string::npos) {
        return entry.substr(at + 1);
      }
      if (entry.starts_with(kSha256Prefix)) {
        return entry;
      }
    }
  }
  for (const auto [key, child] : map) {
    if (std::optional<std::string> digest = FindRepoDigest(child)) {
      return digest;
    }
  }
  return std::nullopt;
}

// find_digest_field (apple.rs:582-609).
std::optional<std::string> FindDigestField(const base::Value& value,
                                           bool allow_id) {
  if (value.is_list()) {
    for (const base::Value& item : value.GetList()) {
      if (std::optional<std::string> digest = FindDigestField(item, allow_id)) {
        return digest;
      }
    }
    return std::nullopt;
  }
  if (!value.is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& map = value.GetDict();
  for (std::string_view key : {"digest", "Digest"}) {
    const std::string* digest = map.FindString(key);
    if (digest && digest->starts_with(kSha256Prefix)) {
      return *digest;
    }
  }
  if (allow_id) {
    for (std::string_view key : {"id", "Id", "ID"}) {
      const std::string* digest = map.FindString(key);
      if (digest && digest->starts_with(kSha256Prefix)) {
        return *digest;
      }
    }
  }
  for (const auto [key, child] : map) {
    if (std::optional<std::string> digest = FindDigestField(child, allow_id)) {
      return digest;
    }
  }
  return std::nullopt;
}

}  // namespace

std::vector<std::string> DockerImageDigestArgs(std::string_view image) {
  return {"image", "inspect", "--format", "{{json .RepoDigests}}",
          std::string(image)};
}

std::vector<std::string> AppleImageInspectArgs(std::string_view image) {
  return {"image", "inspect", std::string(image)};
}

std::vector<std::string> DockerLocalDigests(std::string_view out,
                                            std::string_view image) {
  std::vector<std::string> found;
  const base::expected<OciImageRef, std::string> wanted =
      ParseOciImageRef(image);
  const std::optional<base::Value> digests = ParseJson(out);
  if (!wanted.has_value() || !digests || !digests->is_list()) {
    return found;
  }
  for (const base::Value& item : digests->GetList()) {
    if (!item.is_string()) {
      continue;
    }
    const std::string_view entry = item.GetString();
    const size_t at = entry.rfind('@');
    if (at == std::string_view::npos) {
      continue;
    }
    const base::expected<OciImageRef, std::string> repo =
        ParseOciImageRef(entry.substr(0, at));
    if (repo.has_value() && repo->registry == wanted->registry &&
        repo->repository == wanted->repository) {
      found.emplace_back(entry.substr(at + 1));
    }
  }
  return found;
}

std::string LocalDigestFor(const std::vector<std::string>& local_digests,
                           std::string_view remote_digest) {
  if (!remote_digest.empty()) {
    for (const std::string& local : local_digests) {
      if (local == remote_digest) {
        return local;
      }
    }
  }
  // The first well-formed one, so a malformed first entry cannot hide an
  // update a later one shows (self r2 n7).
  for (const std::string& local : local_digests) {
    if (IsSha256Digest(local)) {
      return local;
    }
  }
  return std::string();
}

std::optional<std::string> ExtractDigest(const base::Value& value) {
  if (std::optional<std::string> digest = FindRepoDigest(value)) {
    return digest;
  }
  if (std::optional<std::string> digest = FindDigestField(value, false)) {
    return digest;
  }
  return FindDigestField(value, true);
}

std::optional<std::string> AppleImageDigest(std::string_view json) {
  const std::optional<base::Value> inspected = ParseJson(json);
  if (!inspected) {
    return std::nullopt;
  }
  return ExtractDigest(*inspected);
}

std::string ManifestBodyDigest(std::string_view body) {
  const std::optional<base::Value> manifest = ParseJson(body);
  if (!manifest || !manifest->is_dict() ||
      manifest->GetDict().FindInt("schemaVersion") != 2) {
    return std::string();
  }
  return base::StrCat(
      {kSha256Prefix, base::HexEncodeLower(crypto::hash::Sha256(body))});
}

base::expected<OciImageRef, std::string> ParseOciImageRef(
    std::string_view image) {
  image = base::TrimWhitespaceASCII(image, base::TRIM_ALL);
  if (image.empty()) {
    return base::unexpected("image reference is empty");
  }
  if (const size_t at = image.rfind('@'); at != std::string_view::npos) {
    base::expected<OciImageRef, std::string> parsed =
        ParseOciImageRef(image.substr(0, at));
    if (parsed.has_value()) {
      parsed->reference = std::string(image.substr(at + 1));
    }
    return parsed;
  }
  // splitDockerDomain (distribution/reference normalize.go), which docker
  // and Apple Container's containerization both follow: the first component
  // names a registry only when a '/' follows it and it holds '.' or ':', is
  // "localhost", or has an uppercase letter. So "alpine:3" is Docker Hub's
  // library/alpine with tag 3, never registry "alpine:3" (X1 r2 I4).
  // Tauri's parser took any first component with ':' or '.' for a registry
  // (apple.rs:618-667), so a tagged short name had no repository and no
  // update check.
  const size_t slash = image.find('/');
  const std::string_view first = slash == std::string_view::npos
                                     ? std::string_view()
                                     : image.substr(0, slash);
  const bool first_is_registry =
      slash != std::string_view::npos &&
      (first.find('.') != std::string_view::npos ||
       first.find(':') != std::string_view::npos || first == "localhost" ||
       base::ToLowerASCII(first) != first);
  OciImageRef ref;
  std::string_view remainder = image;
  if (first_is_registry) {
    ref.registry = std::string(first);
    remainder = image.substr(slash + 1);
    // normalize.go's legacyDefaultDomain.
    if (ref.registry == "index.docker.io") {
      ref.registry = "docker.io";
    }
  } else {
    ref.registry = "docker.io";
  }
  if (remainder.empty() || remainder.front() == ':') {
    return base::unexpected(
        base::StrCat({"image reference '", image, "' has no repository"}));
  }
  ref.repository = std::string(remainder);
  if (ref.registry == "docker.io" &&
      ref.repository.find('/') == std::string::npos) {
    ref.repository = base::StrCat({"library/", ref.repository});
  }
  const size_t last_slash = ref.repository.rfind('/');
  const size_t tag_colon = ref.repository.rfind(':');
  ref.reference = "latest";
  if (tag_colon != std::string::npos &&
      (last_slash == std::string::npos || tag_colon > last_slash)) {
    ref.reference = ref.repository.substr(tag_colon + 1);
    ref.repository.resize(tag_colon);
  }
  return ref;
}

GURL RegistryManifestUrl(const OciImageRef& ref) {
  // GURL strips ASCII whitespace, so "bad host" would become a real https URL.
  auto has_whitespace = [](std::string_view text) {
    return std::ranges::any_of(
        text, [](char c) { return base::IsAsciiWhitespace(c); });
  };
  if (has_whitespace(ref.registry) || has_whitespace(ref.repository) ||
      has_whitespace(ref.reference)) {
    return GURL();
  }
  // Both arms are views: a string literal arm would make a temporary
  // std::string that the view outlives.
  const std::string_view host = ref.registry == "docker.io"
                                    ? std::string_view("registry-1.docker.io")
                                    : std::string_view(ref.registry);
  const GURL url(base::StrCat({"https://", host, "/v2/", ref.repository,
                               "/manifests/", ref.reference}));
  if (!url.is_valid() || !url.SchemeIs(url::kHttpsScheme)) {
    return GURL();
  }
  return url;
}

std::optional<std::map<std::string, std::string>> ParseBearerChallenge(
    std::string_view challenge) {
  challenge = base::TrimWhitespaceASCII(challenge, base::TRIM_ALL);
  constexpr std::string_view kBearer = "Bearer ";
  if (!challenge.starts_with(kBearer)) {
    return std::nullopt;
  }
  challenge.remove_prefix(kBearer.size());
  std::map<std::string, std::string> params;
  for (std::string_view part : base::SplitStringPiece(
           challenge, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL)) {
    const size_t equals = part.find('=');
    if (equals == std::string_view::npos) {
      return std::nullopt;
    }
    std::string_view value = part.substr(equals + 1);
    // trim_matches('"'): every quote at both ends.
    while (value.starts_with('"')) {
      value.remove_prefix(1);
    }
    while (value.ends_with('"')) {
      value.remove_suffix(1);
    }
    params.insert_or_assign(std::string(part.substr(0, equals)),
                            std::string(value));
  }
  return params;
}

GURL RegistryTokenUrl(const std::map<std::string, std::string>& challenge,
                      const OciImageRef& ref) {
  const auto realm = challenge.find("realm");
  if (realm == challenge.end()) {
    return GURL();
  }
  GURL url(realm->second);
  if (!url.is_valid() || !url.SchemeIs(url::kHttpsScheme)) {
    return GURL();
  }
  if (const auto service = challenge.find("service");
      service != challenge.end()) {
    url = net::AppendQueryParameter(url, "service", service->second);
  }
  const auto scope = challenge.find("scope");
  url = net::AppendQueryParameter(
      url, "scope",
      scope != challenge.end()
          ? scope->second
          : base::StrCat({"repository:", ref.repository, ":pull"}));
  return url;
}

std::optional<std::string> RegistryTokenFromBody(std::string_view body) {
  const std::optional<base::Value> parsed = ParseJson(body);
  if (!parsed || !parsed->is_dict()) {
    return std::nullopt;
  }
  const base::Value* token = parsed->GetDict().Find("token");
  if (!token) {
    token = parsed->GetDict().Find("access_token");
  }
  if (!token || !token->is_string()) {
    return std::nullopt;
  }
  // The token goes into an Authorization header, whose setter CHECKs the
  // value: a token server's newline or NUL would crash the browser (self r1
  // I1). Only RFC 6750 b64token characters, bounded, are accepted; registry
  // tokens (JWTs and opaque base64) fit.
  const std::string& text = token->GetString();
  constexpr size_t kMaxTokenLength = 8192;
  if (text.empty() || text.size() > kMaxTokenLength) {
    return std::nullopt;
  }
  size_t index = 0;
  while (index < text.size() &&
         (base::IsAsciiAlphaNumeric(text[index]) || text[index] == '-' ||
          text[index] == '.' || text[index] == '_' || text[index] == '~' ||
          text[index] == '+' || text[index] == '/')) {
    ++index;
  }
  if (index == 0) {
    return std::nullopt;
  }
  while (index < text.size() && text[index] == '=') {
    ++index;
  }
  if (index != text.size()) {
    return std::nullopt;
  }
  return text;
}

std::string LastCheckedText(base::Time now) {
  const int64_t seconds =
      std::max<int64_t>(0, (now - base::Time::UnixEpoch()).InSeconds());
  return base::StrCat({base::NumberToString(seconds), "Z"});
}

bool IsSha256Digest(std::string_view digest) {
  constexpr size_t kHexDigits = 64;
  if (!digest.starts_with(kSha256Prefix) ||
      digest.size() != kSha256Prefix.size() + kHexDigits) {
    return false;
  }
  for (const char c : digest.substr(kSha256Prefix.size())) {
    if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) {
      return false;
    }
  }
  return true;
}

ImageUpdateRefusal ImageUpdateFactsRefusal(bool has_runtime,
                                           bool config_loads) {
  if (!has_runtime) {
    return ImageUpdateRefusal::kNoRuntime;
  }
  if (!config_loads) {
    return ImageUpdateRefusal::kConfigUnreadable;
  }
  return ImageUpdateRefusal::kNone;
}

ImageUpdateRefusal ImageUpdateRefusalFor(const ImageUpdateSubject& subject) {
  if (ImageUpdateRefusal refusal = ImageUpdateFactsRefusal(
          subject.has_runtime, subject.config_loads);
      refusal != ImageUpdateRefusal::kNone) {
    return refusal;
  }
  if (!subject.has_container) {
    return ImageUpdateRefusal::kNoContainer;
  }
  // container.image.contains('@') (updater.rs:133).
  if (subject.configured_image.find('@') != std::string_view::npos) {
    return ImageUpdateRefusal::kPinnedByDigest;
  }
  if (!ManagedContainerImageMatches(subject.recorded_image,
                                    subject.configured_image)) {
    return ImageUpdateRefusal::kOtherImage;
  }
  return ImageUpdateRefusal::kNone;
}

bool ManagedContainerImageMatches(std::string_view current,
                                  std::string_view configured) {
  // Older Desktop updaters started recovered backends under this tag and
  // left the original image in the receipt (setup.rs:322-329).
  return current.empty() || current == configured ||
         current == "magician:previous" ||
         current == "docker.io/library/magician:previous";
}

std::string_view ImageUpdateRefusalText(ImageUpdateRefusal refusal) {
  switch (refusal) {
    case ImageUpdateRefusal::kNoRuntime:
      return kImageUpdateNoRuntimeError;
    case ImageUpdateRefusal::kConfigUnreadable:
      return kImageUpdateConfigError;
    case ImageUpdateRefusal::kNoContainer:
      return kImageUpdateNoContainerError;
    case ImageUpdateRefusal::kPinnedByDigest:
      return kImageUpdatePinnedError;
    case ImageUpdateRefusal::kOtherImage:
      return kImageUpdateOtherImageError;
    case ImageUpdateRefusal::kNone:
      break;
  }
  return std::string_view();
}

base::DictValue UpdateStateValue(std::string_view local_digest,
                                 std::string_view remote_digest,
                                 std::string_view image,
                                 base::Time now) {
  return UpdateStateValue(local_digest, remote_digest, image, now, {});
}

base::DictValue UpdateStateValue(std::string_view local_digest,
                                 std::string_view remote_digest,
                                 std::string_view image,
                                 base::Time now,
                                 const AppUpdateCheckState& app) {
  base::Value container_update;
  if (IsSha256Digest(local_digest) && IsSha256Digest(remote_digest) &&
      local_digest != remote_digest) {
    container_update = base::Value(base::DictValue()
                                       .Set("current_digest", local_digest)
                                       .Set("remote_digest", remote_digest)
                                       .Set("image", image));
  }
  return base::DictValue()
      .Set("container_update", std::move(container_update))
      .Set("has_app_update", !app.version.empty())
      .Set("app_feed_checked", app.feed_checked)
      .Set("app_updates_configured", app.feed_configured)
      .Set("app_update_version",
           app.version.empty() ? base::Value() : base::Value(app.version))
      .Set("app_update_url",
           app.url.empty() ? base::Value() : base::Value(app.url))
      .Set("app_update_size",
           app.size.empty() ? base::Value() : base::Value(app.size))
      .Set("app_update_sha256",
           app.sha256.empty() ? base::Value() : base::Value(app.sha256))
      .Set("app_update_error",
           app.error.empty() ? base::Value() : base::Value(app.error))
      .Set("last_checked", LastCheckedText(now));
}

}  // namespace magican::runtime
