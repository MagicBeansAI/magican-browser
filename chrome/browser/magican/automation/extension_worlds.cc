// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/extension_worlds.h"

#include <optional>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"

namespace magican::automation {

namespace {

constexpr char kExtensionOriginPrefix[] = "chrome-extension://";

// The context part of a V8 object id, "<isolate>.<context>.<id>".
std::optional<int> ContextOfObjectId(std::string_view object_id) {
  std::vector<std::string_view> parts = base::SplitStringPiece(
      object_id, ".", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  int context = 0;
  if (parts.size() != 3 || !base::StringToInt(parts[1], &context)) {
    return std::nullopt;
  }
  return context;
}

}  // namespace

ExtensionWorlds::ExtensionWorlds() = default;
ExtensionWorlds::~ExtensionWorlds() = default;

bool ExtensionWorlds::IsExtensionContext(const std::set<int>& ids,
                                         std::optional<int> id) const {
  return id && ids.contains(*id);
}

bool ExtensionWorlds::OnEvent(const std::string& session_id,
                              std::string_view method,
                              const base::DictValue& params) {
  static const std::set<int> kNone;
  auto found = context_ids_.find(session_id);
  const std::set<int>& ids =
      found == context_ids_.end() ? kNone : found->second;
  if (method == "Runtime.executionContextCreated") {
    const base::DictValue* context = params.FindDict("context");
    const std::string* origin =
        context ? context->FindString("origin") : nullptr;
    if (!origin || !base::StartsWith(*origin, kExtensionOriginPrefix)) {
      return true;
    }
    if (std::optional<int> id = context->FindInt("id")) {
      context_ids_[session_id].insert(*id);
    }
    if (const std::string* unique = context->FindString("uniqueId")) {
      unique_ids_.insert(*unique);
    }
    return false;
  }
  if (method == "Runtime.executionContextDestroyed") {
    const std::string* unique = params.FindString("executionContextUniqueId");
    return !IsExtensionContext(ids, params.FindInt("executionContextId")) &&
           !(unique && unique_ids_.contains(*unique));
  }
  if (method == "Runtime.consoleAPICalled" ||
      method == "Runtime.bindingCalled") {
    return !IsExtensionContext(ids, params.FindInt("executionContextId"));
  }
  if (method == "Runtime.exceptionThrown") {
    return !IsExtensionContext(
        ids, params.FindIntByDottedPath("exceptionDetails.executionContextId"));
  }
  if (method == "Runtime.inspectRequested") {
    const std::string* object_id =
        params.FindStringByDottedPath("object.objectId");
    return !(object_id &&
             IsExtensionContext(ids, ContextOfObjectId(*object_id)));
  }
  return true;
}

bool ExtensionWorlds::ValueTargets(const std::set<int>& ids,
                                   const base::Value& value,
                                   std::string_view key) const {
  if (value.is_dict()) {
    for (const auto [child_key, child] : value.GetDict()) {
      if (ValueTargets(ids, child, child_key)) {
        return true;
      }
    }
    return false;
  }
  if (value.is_list()) {
    for (const base::Value& child : value.GetList()) {
      if (ValueTargets(ids, child, key)) {
        return true;
      }
    }
    return false;
  }
  if (key == "contextId" || key == "executionContextId") {
    return value.is_int() && ids.contains(value.GetInt());
  }
  if (key == "uniqueContextId" && value.is_string()) {
    return unique_ids_.contains(value.GetString());
  }
  if (key == "objectId" && value.is_string()) {
    return IsExtensionContext(ids, ContextOfObjectId(value.GetString()));
  }
  return false;
}

bool ExtensionWorlds::Targets(const std::string& session_id,
                              const base::DictValue& params) const {
  if (context_ids_.empty() && unique_ids_.empty()) {
    return false;
  }
  static const std::set<int> kNone;
  auto found = context_ids_.find(session_id);
  const std::set<int>& ids =
      found == context_ids_.end() ? kNone : found->second;
  for (const auto [key, value] : params) {
    if (ValueTargets(ids, value, key)) {
      return true;
    }
  }
  return false;
}

}  // namespace magican::automation
