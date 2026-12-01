// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/world_guard.h"

#include <optional>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"

namespace magican::automation {

namespace {

constexpr char kExtensionOriginPrefix[] = "chrome-extension://";

// An integer exactly as V8 writes one: an optional '-', then digits with no
// leading zero. Anything V8 might also accept (whitespace, '+', leading
// zeros) is not canonical and is refused.
bool IsCanonicalInteger(std::string_view part) {
  if (base::StartsWith(part, "-")) {
    part.remove_prefix(1);
  }
  if (part.empty() || (part.size() > 1 && part[0] == '0')) {
    return false;
  }
  for (char c : part) {
    if (!base::IsAsciiDigit(c)) {
      return false;
    }
  }
  return true;
}

// The context of a V8 object id, "<isolate>.<context>.<id>"
// (remote-object-id.cc:15-19), if it is in canonical form.
std::optional<int> ContextOfObjectId(std::string_view object_id) {
  std::vector<std::string_view> parts = base::SplitStringPiece(
      object_id, ".", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (parts.size() != 3) {
    return std::nullopt;
  }
  for (std::string_view part : parts) {
    if (!IsCanonicalInteger(part)) {
      return std::nullopt;
    }
  }
  int context = 0;
  if (!base::StringToInt(parts[1], &context)) {
    return std::nullopt;
  }
  return context;
}

}  // namespace

WorldGuard::SessionContexts::SessionContexts() = default;
WorldGuard::SessionContexts::~SessionContexts() = default;

WorldGuard::WorldGuard() = default;
WorldGuard::~WorldGuard() = default;

bool WorldGuard::OnEvent(const std::string& session_id,
                         std::string_view method,
                         const base::DictValue& params) {
  if (method == "Runtime.executionContextCreated") {
    const base::DictValue* context = params.FindDict("context");
    if (!context) {
      return true;
    }
    const std::string* origin = context->FindString("origin");
    const bool extension =
        origin && base::StartsWith(*origin, kExtensionOriginPrefix);
    SessionContexts& contexts = sessions_[session_id];
    if (std::optional<int> id = context->FindInt("id")) {
      (extension ? contexts.extension : contexts.allowed).insert(*id);
    }
    if (const std::string* unique = context->FindString("uniqueId")) {
      (extension ? extension_unique_ : allowed_unique_).insert(*unique);
    }
    return !extension;
  }

  auto found = sessions_.find(session_id);
  if (found == sessions_.end()) {
    return true;
  }
  const std::set<int>& extension = found->second.extension;
  auto is_extension = [&extension](std::optional<int> id) {
    return id && extension.contains(*id);
  };
  if (method == "Runtime.executionContextDestroyed") {
    const std::string* unique = params.FindString("executionContextUniqueId");
    return !is_extension(params.FindInt("executionContextId")) &&
           !(unique && extension_unique_.contains(*unique));
  }
  if (method == "Runtime.consoleAPICalled" ||
      method == "Runtime.bindingCalled") {
    return !is_extension(params.FindInt("executionContextId"));
  }
  if (method == "Runtime.exceptionThrown") {
    return !is_extension(
        params.FindIntByDottedPath("exceptionDetails.executionContextId"));
  }
  if (method == "Runtime.inspectRequested") {
    const std::string* object_id =
        params.FindStringByDottedPath("object.objectId");
    return !(object_id && is_extension(ContextOfObjectId(*object_id)));
  }
  return true;
}

void WorldGuard::OnIsolatedWorldCreated(const std::string& session_id,
                                        const base::DictValue& result) {
  if (std::optional<int> id = result.FindInt("executionContextId")) {
    SessionContexts& contexts = sessions_[session_id];
    if (!contexts.extension.contains(*id)) {
      contexts.allowed.insert(*id);
    }
  }
}

bool WorldGuard::ValueAllowed(const SessionContexts* contexts,
                              const base::Value& value,
                              std::string_view key) const {
  if (value.is_dict()) {
    for (const auto [child_key, child] : value.GetDict()) {
      if (!ValueAllowed(contexts, child, child_key)) {
        return false;
      }
    }
    return true;
  }
  if (value.is_list()) {
    for (const base::Value& child : value.GetList()) {
      if (!ValueAllowed(contexts, child, key)) {
        return false;
      }
    }
    return true;
  }
  if (key == "contextId" || key == "executionContextId") {
    // A double such as 7.0 would reach content as 7: not an integer here,
    // not allowed.
    return value.is_int() && contexts &&
           contexts->allowed.contains(value.GetInt());
  }
  if (key == "uniqueContextId") {
    return value.is_string() && allowed_unique_.contains(value.GetString());
  }
  if (key == "objectId") {
    if (!value.is_string()) {
      return false;
    }
    std::optional<int> context = ContextOfObjectId(value.GetString());
    return context && contexts && contexts->allowed.contains(*context);
  }
  return true;
}

bool WorldGuard::Allows(const std::string& session_id,
                        const base::DictValue& params) const {
  auto found = sessions_.find(session_id);
  const SessionContexts* contexts =
      found == sessions_.end() ? nullptr : &found->second;
  for (const auto [key, value] : params) {
    if (!ValueAllowed(contexts, value, key)) {
      return false;
    }
  }
  return true;
}

}  // namespace magican::automation
