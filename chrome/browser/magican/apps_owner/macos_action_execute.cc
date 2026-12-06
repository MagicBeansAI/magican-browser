// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_action_execute.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/macos_action_request.h"
#include "chrome/browser/magican/apps_owner/macos_application_identity.h"
#include "chrome/browser/magican/apps_owner/macos_observation_fence.h"
#include "chrome/browser/magican/apps_owner/macos_private_io.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

constexpr size_t kPreflightLimit = 512 * 1024;
constexpr size_t kReplyMetadataLimit = 4096;
using Kind = MacosActionRequest::Kind;
using credential::AppsOwnerReply;

AppsOwnerReply Refuse() {
  return {503, R"({"error":"Mac Apps action unavailable"})"};
}

void VisitObjects(const base::DictValue& root,
                  base::FunctionRef<void(const base::DictValue&)> visit) {
  std::vector<const base::Value*> pending;
  const auto append = [&](const base::DictValue& dict) {
    visit(dict);
    for (const auto [key, value] : dict) {
      pending.push_back(&value);
    }
  };
  append(root);
  while (!pending.empty()) {
    const auto* value = pending.back();
    pending.pop_back();
    if (const auto* dict = value->GetIfDict()) {
      append(*dict);
    } else if (const auto* list = value->GetIfList()) {
      for (const auto& entry : *list) {
        pending.push_back(&entry);
      }
    }
  }
}

bool PermissionGranted(const base::Value& value) {
  if (value.is_bool()) {
    return value.GetBool();
  }
  if (const auto* text = value.GetIfString()) {
    const auto status = base::ToLowerASCII(*text);
    return status == "granted" || status == "authorized" || status == "trusted";
  }
  const auto* dict = value.GetIfDict();
  return dict &&
         (dict->FindBool("granted") == true ||
          dict->FindBool("authorized") == true ||
          dict->FindBool("trusted") == true ||
          dict->FindBool("allowed") == true);
}

std::string PermissionKey(std::string_view key) {
  std::string result;
  for (char c : key) {
    if (base::IsAsciiAlphaNumeric(c)) {
      result.push_back(base::ToLowerASCII(c));
    }
  }
  return result;
}

}  // namespace

std::optional<std::string> ObserveMacosCuaTccPolicy(MacosPrivateIo& io) {
  const auto permissions = io.Call(
      "check_permissions", base::DictValue().Set("prompt", false),
      kPreflightLimit);
  if (!permissions) {
    return std::nullopt;
  }
  bool accessibility = false;
  bool recording = false;
  VisitObjects(*permissions, [&](const base::DictValue& object) {
    for (const auto [key, value] : object) {
      const auto name = PermissionKey(key);
      if (name == "accessibility" || name == "accessibilitypermission" ||
          name == "axtrusted") {
        accessibility |= PermissionGranted(value);
      }
      if (name == "screenrecording" || name == "screencapture" ||
          name == "screenrecordingpermission") {
        recording |= PermissionGranted(value);
      }
    }
  });
  const auto canonical = base::StrCat({
      R"({"accessibility":)", accessibility ? "true" : "false",
      R"(,"schema":"magician.app-macos-host-tcc-observation.v1","screen_recording":)",
      recording ? "true" : "false", "}"});
  return accessibility
             ? std::optional(base::StrCat(
                   {"blake3:", credential::Blake3DocumentHex(canonical)}))
             : std::nullopt;
}

namespace {

bool CheckTcc(MacosPrivateIo& io, const MacosActionAuthority& authority) {
  return ObserveMacosCuaTccPolicy(io) == authority.tcc_policy_digest;
}

std::optional<uint32_t> Identifier(
    const base::DictValue& object,
    std::initializer_list<std::string_view> keys) {
  for (auto key : keys) {
    const auto id = object.FindDouble(key);
    if (id && *id > 0 && *id <= std::numeric_limits<uint32_t>::max() &&
        std::floor(*id) == *id) {
      return static_cast<uint32_t>(*id);
    }
  }
  return std::nullopt;
}

std::set<int> RunningProcesses(MacosPrivateIo& io, std::string_view bundle) {
  std::set<int> processes;
  const auto apps = io.Call("list_apps", base::DictValue(), kPreflightLimit);
  if (!apps) {
    return processes;
  }
  VisitObjects(*apps, [&](const base::DictValue& app) {
    for (auto key : {"bundle_id", "bundleId", "bundle_identifier"}) {
      const auto* value = app.FindString(key);
      if (value && *value == bundle) {
        const auto pid = Identifier(app, {"pid", "process_id", "processId"});
        if (pid && *pid <= static_cast<uint32_t>(std::numeric_limits<int>::max())) {
          processes.insert(static_cast<int>(*pid));
        }
        break;
      }
    }
  });
  return processes;
}

std::set<uint32_t> Windows(MacosPrivateIo& io, int pid) {
  std::set<uint32_t> ids;
  const auto windows = io.Call(
      "list_windows", base::DictValue().Set("pid", pid), kPreflightLimit);
  if (!windows) {
    return ids;
  }
  VisitObjects(*windows, [&](const base::DictValue& window) {
    auto id = Identifier(window, {"window_id", "windowId"});
    if (!id && (window.Find("title") || window.Find("name") ||
                window.Find("bounds") || window.Find("frame") ||
                window.Find("pid"))) {
      id = Identifier(window, {"id"});
    }
    if (id) {
      ids.insert(*id);
    }
  });
  return ids;
}

bool Revalidate(MacosPrivateIo& io,
                const MacosActionAuthority& authority,
                MacosActionRequest& action) {
  const auto approved = authority.app_identities.find(action.bundle_id);
  if (approved == authority.app_identities.end() ||
      ReadMacosApplicationIdentity(action.bundle_id, action.pid) != approved->second ||
      !CheckTcc(io, authority)) {
    return false;
  }
  if (action.pid || action.kind == Kind::kObserveApplication) {
    const auto pids = RunningProcesses(io, action.bundle_id);
    if (action.kind == Kind::kObserveApplication) {
      if (pids.size() != 1) {
        return false;
      }
      action.pid = *pids.begin();
      const auto windows = Windows(io, *action.pid);
      if (windows.size() != 1) {
        return false;
      }
      action.window_id = *windows.begin();
      action.arguments.Set("pid", *action.pid);
      action.arguments.Set("window_id", static_cast<double>(*action.window_id));
    } else if (!pids.contains(*action.pid) ||
               (action.window_id &&
                !Windows(io, *action.pid).contains(*action.window_id))) {
      return false;
    }
  }
  if (action.observation_fence_digest) {
    if (!action.pid || !action.window_id) {
      return false;
    }
    auto args = base::DictValue()
                    .Set("pid", *action.pid)
                    .Set("window_id", static_cast<double>(*action.window_id))
                    .Set("include_screenshot", false);
    const auto fresh = io.Call("get_window_state", std::move(args),
                                action.observation_fence_limit + kReplyMetadataLimit);
    const auto encoded = fresh ? base::WriteJson(*fresh) : std::nullopt;
    if (!encoded || encoded->size() > action.observation_fence_limit ||
        !RebindMacosActionToObservation(*fresh, action)) {
      return false;
    }
  }
  return CheckTcc(io, authority) &&
         ReadMacosApplicationIdentity(action.bundle_id, action.pid) == approved->second;
}

}  // namespace

namespace internal {

std::optional<std::string> EncodeMacosActionReceipt(
    const base::DictValue& receipt,
    uint64_t tcc_epoch,
    size_t result_limit) {
  auto encoded = base::WriteJsonWithOptions(
      receipt, base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!encoded) {
    return std::nullopt;
  }
  // TCC epochs are exact u64s on the wire. A base::Value number would lose
  // precision for large epochs.
  encoded->pop_back();
  if (!receipt.empty()) {
    encoded->push_back(',');
  }
  base::StrAppend(&*encoded,
                  {R"("tcc_epoch":)", base::NumberToString(tcc_epoch), "}"});
  if (encoded->size() > result_limit) {
    return std::nullopt;
  }
  return encoded;
}

}  // namespace internal

credential::AppsOwnerReply ExecuteMacosAction(
    MacosPrivateIo& io,
    const MacosActionAuthority& authority,
    MacosActionRequest action) {
  if (!Revalidate(io, authority, action)) {
    return Refuse();
  }
  const auto reply_limit = action.result_limit + action.evidence_limit +
                           kReplyMetadataLimit;
  auto output = io.Call(action.cua_verb, std::move(action.arguments),
                        reply_limit);
  auto serialized = output ? base::WriteJson(*output) : std::nullopt;
  if (!serialized) {
    return Refuse();
  }
  base::DictValue receipt;
  receipt.Set("schema", "magician.app-macos-host-result.v1");
  receipt.Set("correlation_ref", base::StrCat({"app-macos-host:", action.nonce}));
  receipt.Set("effect_binding_digest", action.effect_digest);
  receipt.Set("tcc_policy_digest", authority.tcc_policy_digest);
  receipt.Set("outcome", "completed");
  if (action.kind == Kind::kObserveWindow ||
      action.kind == Kind::kObserveApplication) {
    const auto approved = authority.app_identities.find(action.bundle_id);
    if (!action.pid || !action.window_id ||
        serialized->size() > action.evidence_limit ||
        MacosObservationHasProtectedContent(*output) ||
        approved == authority.app_identities.end() || !CheckTcc(io, authority) ||
        ReadMacosApplicationIdentity(action.bundle_id, action.pid) != approved->second) {
      return Refuse();
    }
    receipt.Set("observation", std::move(*serialized));
    receipt.Set("process_id", *action.pid);
    receipt.Set("window_id", static_cast<double>(*action.window_id));
  } else if (serialized->size() > action.result_limit ||
             (action.kind == Kind::kLaunch &&
              ReadMacosApplicationIdentity(action.bundle_id, std::nullopt) !=
                  authority.app_identities.find(action.bundle_id)->second)) {
    // Execution already returned a terminal reply. No action is replayed.
    return {409, R"({"error":"Mac Apps action completed without a verified result"})"};
  }
  auto encoded = internal::EncodeMacosActionReceipt(
      receipt, authority.tcc_epoch, action.result_limit);
  return encoded ? AppsOwnerReply{200, std::move(*encoded)} : Refuse();
}

}  // namespace magican::apps_owner
