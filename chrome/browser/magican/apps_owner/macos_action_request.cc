// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_action_request.h"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

#include "base/containers/fixed_flat_map.h"
#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "crypto/secure_util.h"

namespace magican::apps_owner {
namespace {

using Kind = MacosActionRequest::Kind;
constexpr std::string_view kWire = "magician.app-macos-host-wire.v2";
constexpr uint64_t kMaxPayload = 16 * 1024 * 1024;
constexpr std::string_view kHex = "0123456789abcdef";
constexpr auto kClaims = std::to_array<std::string_view>({
    "schema",
    "key_id",
    "nonce",
    "host_identity_digest",
    "installation_id",
    "installation_generation",
    "run_ref",
    "grant_revision",
    "grant_digest",
    "policy_digest",
    "grant_descriptor_digest",
    "target_policy_digest",
    "owner_profile_digest",
    "owner_implementation_digest",
    "cua_driver_binary_digest",
    "owner_target_ref",
    "owner_target_digest",
    "session_binding_digest",
    "resource_lease_ref",
    "effect_binding_digest",
    "interactive_permit_digest",
    "action_ref",
    "action_class",
    "input_digest",
    "input_bytes",
    "observation_digest",
    "observation_content_digest",
    "observation_revalidation_byte_ceiling",
    "result_byte_ceiling",
    "evidence_byte_ceiling",
    "bundle_id",
    "application_identity_digest",
    "tcc_policy_digest",
    "tcc_epoch",
    "issued_at_ms",
    "expires_at_ms",
});

constexpr auto kCommonActionFields = std::to_array<std::string_view>(
    {"operation", "bundle_id", "process_id", "window_id", "observation_ref"});

struct Verb {
  Kind kind;
  std::string_view cua;
  std::string_view permit_class;
  size_t common_fields;
  std::array<std::string_view, 3> extra;
  size_t extra_fields;
};

constexpr auto kVerbs = base::MakeFixedFlatMap<std::string_view, Verb>({
    {"launch", {Kind::kLaunch, "launch_app", "navigate_or_launch", 2, {}, 0}},
    {"focus", {Kind::kFocus, "bring_to_front", "navigate_or_launch", 3, {}, 0}},
    {"observe", {Kind::kObserveWindow, "get_window_state", "observe", 4, {}, 0}},
    {"observe_application",
     {Kind::kObserveApplication, "get_window_state", "observe", 2, {}, 0}},
    {"click_element",
     {Kind::kClickElement, "click", "outward_commit", 5,
      {"element_token", "click_count"}, 2}},
    {"type_text",
     {Kind::kTypeText, "type_text", "interact", 5, {"element_token", "text"}, 2}},
    {"press_key",
     {Kind::kPressKey, "press_key", "outward_commit", 5, {"key", "modifiers"},
      2}},
    {"scroll_element",
     {Kind::kScrollElement, "scroll", "interact", 5,
      {"element_token", "direction", "amount"}, 3}},
    {"drag_elements",
     {Kind::kDragElements, "drag", "outward_commit", 5,
      {"source_element_token", "destination_element_token",
       "screenshot_scale_millis"}, 3}},
});

std::string_view Text(const base::DictValue& object, std::string_view field) {
  const auto* text = object.FindString(field);
  return text ? std::string_view(*text) : std::string_view();
}

bool IsDigest(std::string_view value) {
  return value.size() == 71 && value.starts_with("blake3:") &&
         base::ContainsOnlyChars(value.substr(7), kHex);
}

bool IsToken(std::string_view token, size_t max) {
  return !token.empty() && token.size() <= max &&
         std::ranges::all_of(token, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) ||
                  std::string_view("_-.:/@#").find(ch) != std::string_view::npos;
         });
}

bool IsBundleId(std::string_view value) {
  return value.size() <= 255 && value.contains('.') && !value.starts_with('.') &&
         !value.ends_with('.') && !value.contains("..") &&
         std::ranges::all_of(value, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) || ch == '.' || ch == '-';
         });
}

std::optional<uint32_t> ElementIndex(std::string_view token) {
  if (token.size() < 11 || !token.starts_with('s') || token[9] != ':' ||
      !base::ContainsOnlyChars(token.substr(1, 8), kHex)) {
    return std::nullopt;
  }
  const auto index = token.substr(10);
  unsigned value;
  return index.size() <= 10 && (index.size() == 1 || index.front() != '0') &&
                 std::ranges::all_of(index, base::IsAsciiDigit<char>) &&
                 base::StringToUint(index, &value)
             ? std::optional<uint32_t>(value)
             : std::nullopt;
}

bool LowerKey(const base::DictValue& action, base::DictValue& output) {
  constexpr auto kKeys =
      base::MakeFixedFlatMap<std::string_view, std::string_view>({
          {"return", "return"}, {"tab", "tab"}, {"escape", "escape"},
          {"space", "space"}, {"backspace", "delete"},
          {"delete_forward", "delete"}, {"arrow_up", "up"},
          {"arrow_down", "down"}, {"arrow_left", "left"},
          {"arrow_right", "right"}, {"home", "home"}, {"end", "end"},
          {"page_up", "pageup"}, {"page_down", "pagedown"},
      });
  constexpr auto kModifiers =
      base::MakeFixedFlatMap<std::string_view, std::string_view>({
          {"command", "cmd"}, {"option", "alt"}, {"control", "ctrl"},
          {"shift", "shift"},
      });
  const auto name = Text(action, "key");
  const auto key = kKeys.find(name);
  const auto* modifiers = action.FindList("modifiers");
  if (key == kKeys.end() || !modifiers || modifiers->size() > kModifiers.size()) {
    return false;
  }
  base::ListValue lowered;
  for (const auto& modifier : *modifiers) {
    const auto* value = modifier.GetIfString();
    const auto mapped = value ? kModifiers.find(*value) : kModifiers.end();
    if (mapped == kModifiers.end() ||
        std::ranges::any_of(lowered, [&](const base::Value& existing) {
          return existing.GetString() == mapped->second;
        })) {
      return false;
    }
    lowered.Append(mapped->second);
  }
  if (name == "delete_forward") {
    lowered.Append("fn");
  }
  output.Set("key", key->second);
  output.Set("modifiers", std::move(lowered));
  return true;
}

bool LowerAction(const base::DictValue& action, MacosActionRequest& request) {
  auto& args = request.arguments;
  if (request.pid) {
    args.Set("pid", *request.pid);
  }
  if (request.window_id) {
    args.Set("window_id", static_cast<double>(*request.window_id));
  }
  switch (request.kind) {
    case Kind::kLaunch:
      args.Set("bundle_id", request.bundle_id);
      return true;
    case Kind::kFocus:
    case Kind::kObserveWindow:
    case Kind::kObserveApplication:
      return true;
    case Kind::kPressKey:
      return LowerKey(action, args);
    case Kind::kDragElements: {
      const auto source = Text(action, "source_element_token");
      const auto destination = Text(action, "destination_element_token");
      const auto from = ElementIndex(source);
      const auto to = ElementIndex(destination);
      const auto scale = action.FindInt("screenshot_scale_millis");
      if (!from || !to || *from == *to || source.substr(0, 9) !=
                                              destination.substr(0, 9) ||
          !scale || *scale < 500 || *scale > 4000) {
        return false;
      }
      request.element_indexes = {*from, *to};
      request.drag_scale_millis = *scale;
      return true;
    }
    case Kind::kClickElement:
    case Kind::kTypeText:
    case Kind::kScrollElement:
      break;
  }
  const auto element = ElementIndex(Text(action, "element_token"));
  if (!element) {
    return false;
  }
  request.element_indexes = {*element};
  if (request.kind == Kind::kClickElement) {
    const auto count = action.FindInt("click_count");
    if (count == 2) {
      request.cua_verb = "double_click";
    }
    return count == 1 || count == 2;
  }
  if (request.kind == Kind::kTypeText) {
    const auto text = Text(action, "text");
    if (text.empty() || text.size() > 64 * 1024) {
      return false;
    }
    for (size_t i = 0; i < text.size(); ++i) {
      base_icu::UChar32 ch;
      if (!base::ReadUnicodeCharacter(text, &i, &ch) ||
          base::IsUnicodeControl(ch)) {
        return false;
      }
    }
    args.Set("text", text);
    return true;
  }
  const auto direction = Text(action, "direction");
  const auto amount = action.FindInt("amount");
  if ((direction != "up" && direction != "down" && direction != "left" &&
       direction != "right") ||
      !amount || *amount < 1 || *amount > 50) {
    return false;
  }
  args.Set("direction", direction);
  args.Set("amount", *amount);
  return true;
}

// Rust's signed structs have a prescribed field order. Reorder object fields
// without converting integer values through doubles. The signed engine sends
// serde_json tokens, including the original escaped string spelling.
std::string OrderedObject(base::span<const std::string_view> fields,
                          base::span<const std::string_view> tokens) {
  std::string json = "{";
  for (size_t i = 0; i < fields.size(); ++i) {
    if (i != 0) {
      json.push_back(',');
    }
    base::StrAppend(&json, {"\"", fields[i], "\":", tokens[i]});
  }
  json.push_back('}');
  return json;
}

bool Integer(std::string_view token, uint64_t& value) {
  return base::StringToUint64(token, &value) &&
         base::NumberToString(value) == token;
}

}  // namespace

bool IsMacosProtectedApplication(std::string_view bundle_id) {
  const std::string id = base::ToLowerASCII(bundle_id);
  constexpr auto kProtected = std::to_array<std::string_view>({
      "com.apple.systempreferences", "com.apple.systemsettings",
      "com.apple.keychainaccess", "com.apple.securityagent",
      "com.apple.terminal", "com.googlecode.iterm2", "com.apple.scripteditor2",
      "com.apple.automator", "com.apple.shortcuts", "com.apple.activitymonitor",
      "com.1password.1password", "com.agilebits.onepassword7",
  });
  return std::ranges::find(kProtected, id) != kProtected.end() ||
         id.contains("passwordmanager") || id.contains("authenticator");
}

std::optional<MacosActionRequest> VerifyMacosActionRequest(
    std::string_view body,
    const MacosActionAuthority& authority,
    int64_t now_ms) {
  constexpr auto kRequestFields =
      std::to_array<std::string_view>({"claims", "action", "signature"});
  const auto parsed = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* claims = parsed ? parsed->FindDict("claims") : nullptr;
  const auto* action = parsed ? parsed->FindDict("action") : nullptr;
  std::array<std::string_view, kRequestFields.size()> request_tokens{};
  std::array<std::string_view, kClaims.size()> claim_tokens{};
  if (now_ms < 0 || !claims || !action ||
      !ReadClosedObjectTokens(body, kRequestFields, request_tokens) ||
      !ReadClosedObjectTokens(request_tokens[0], kClaims, claim_tokens) ||
      std::ranges::any_of(claim_tokens, &std::string_view::empty)) {
    return std::nullopt;
  }
  const auto found = kVerbs.find(Text(*action, "operation"));
  if (found == kVerbs.end()) {
    return std::nullopt;
  }
  const auto& verb = found->second;
  std::array<std::string_view, 8> action_fields{};
  std::array<std::string_view, 8> action_tokens{};
  std::ranges::copy(base::span(kCommonActionFields).first(verb.common_fields),
                    action_fields.begin());
  std::ranges::copy(base::span(verb.extra).first(verb.extra_fields),
                    action_fields.begin() + verb.common_fields);
  const size_t action_size = verb.common_fields + verb.extra_fields;
  const auto names = base::span(action_fields).first(action_size);
  const auto tokens = base::span(action_tokens).first(action_size);
  if (!ReadClosedObjectTokens(request_tokens[1], names, tokens) ||
      std::ranges::any_of(tokens, &std::string_view::empty)) {
    return std::nullopt;
  }
  const auto material =
      base::StrCat({R"({"domain":")", kWire, R"(","claims":)",
                    OrderedObject(kClaims, claim_tokens), R"(,"action":)",
                    OrderedObject(names, tokens), "}"});
  const auto signature = Text(*parsed, "signature");
  credential::Blake3Hasher mac(authority.key);
  mac.Update(base::as_byte_span(material));
  const auto expected = mac.FinalHex();
  if (!crypto::SecureMemEqual(base::as_byte_span(signature),
                              base::as_byte_span(expected))) {
    return std::nullopt;
  }

  const auto bundle = Text(*action, "bundle_id");
  const auto app = authority.app_identities.find(bundle);
  const auto nonce = Text(*claims, "nonce");
  if (Text(*claims, "schema") != kWire ||
      Text(*claims, "key_id") != authority.key_id ||
      Text(*claims, "host_identity_digest") != authority.host_identity_digest ||
      Text(*claims, "owner_profile_digest") != authority.owner_profile_digest ||
      Text(*claims, "owner_implementation_digest") !=
          authority.owner_implementation_digest ||
      Text(*claims, "cua_driver_binary_digest") != authority.cua_binary_digest ||
      Text(*claims, "tcc_policy_digest") != authority.tcc_policy_digest ||
      Text(*claims, "action_class") != verb.permit_class ||
      Text(*claims, "bundle_id") != bundle || !IsBundleId(bundle) ||
      IsMacosProtectedApplication(bundle) ||
      app == authority.app_identities.end() ||
      Text(*claims, "application_identity_digest") != app->second ||
      !IsToken(nonce, 192) ||
      !IsToken(Text(*claims, "installation_id"), 128)) {
    return std::nullopt;
  }
  for (auto name : {"run_ref", "owner_target_ref", "resource_lease_ref",
                    "action_ref"}) {
    if (!IsToken(Text(*claims, name), 192)) {
      return std::nullopt;
    }
  }
  for (auto name : {"grant_digest", "policy_digest", "grant_descriptor_digest",
                    "target_policy_digest", "owner_target_digest",
                    "session_binding_digest", "effect_binding_digest",
                    "interactive_permit_digest", "input_digest"}) {
    if (!IsDigest(Text(*claims, name))) {
      return std::nullopt;
    }
  }
  const auto claim = [&](std::string_view name) {
    return claim_tokens[static_cast<size_t>(
        std::ranges::find(kClaims, name) - kClaims.begin())];
  };
  for (auto name : {"installation_generation", "grant_revision", "input_bytes"}) {
    uint64_t value;
    if (!Integer(claim(name), value) || value == 0) {
      return std::nullopt;
    }
  }
  uint64_t epoch;
  uint64_t result_limit;
  uint64_t evidence_limit;
  int64_t issued;
  int64_t expires;
  if (!Integer(claim("tcc_epoch"), epoch) || epoch == 0 ||
      epoch != authority.tcc_epoch ||
      !Integer(claim("result_byte_ceiling"), result_limit) ||
      result_limit == 0 || result_limit > kMaxPayload ||
      !Integer(claim("evidence_byte_ceiling"), evidence_limit) ||
      evidence_limit > kMaxPayload ||
      ((evidence_limit > 0) != (verb.permit_class == "observe")) ||
      !base::StringToInt64(claim("issued_at_ms"), &issued) || issued < 0 ||
      (issued > now_ms && issued - now_ms > 5000) ||
      !base::StringToInt64(claim("expires_at_ms"), &expires) ||
      expires <= now_ms || expires <= issued || expires - issued > 30000) {
    return std::nullopt;
  }
  MacosActionRequest request{
      .kind = verb.kind,
      .cua_verb = verb.cua,
      .bundle_id = std::string(bundle),
      .nonce = std::string(nonce),
      .effect_digest = std::string(Text(*claims, "effect_binding_digest")),
      .result_limit = static_cast<size_t>(result_limit),
      .evidence_limit = static_cast<size_t>(evidence_limit),
      .expires_at_ms = expires,
  };
  if (verb.common_fields >= 3) {
    const auto pid = action->FindInt("process_id");
    if (!pid || *pid <= 0) {
      return std::nullopt;
    }
    request.pid = *pid;
  }
  if (verb.common_fields >= 4) {
    uint64_t window;
    if (!Integer(tokens[3], window) || window == 0 ||
        window > std::numeric_limits<uint32_t>::max()) {
      return std::nullopt;
    }
    request.window_id = static_cast<uint32_t>(window);
  }
  if (verb.common_fields == 5) {
    const auto reference = Text(*action, "observation_ref");
    const auto digest = Text(*claims, "observation_digest");
    const auto fence = Text(*claims, "observation_content_digest");
    uint64_t limit;
    if (!IsDigest(digest) || !IsDigest(fence) ||
        !reference.starts_with("interactive-observation:") ||
        reference.substr(sizeof("interactive-observation:") - 1) !=
            digest.substr(7) ||
        !Integer(claim("observation_revalidation_byte_ceiling"), limit) ||
        limit == 0 || limit > kMaxPayload) {
      return std::nullopt;
    }
    request.observation_fence_digest = std::string(fence);
    request.observation_fence_limit = static_cast<size_t>(limit);
  } else if (claim("observation_digest") != "null" ||
             claim("observation_content_digest") != "null" ||
             claim("observation_revalidation_byte_ceiling") != "null") {
    return std::nullopt;
  }
  if (!LowerAction(*action, request)) {
    return std::nullopt;
  }
  return request;
}

}  // namespace magican::apps_owner
