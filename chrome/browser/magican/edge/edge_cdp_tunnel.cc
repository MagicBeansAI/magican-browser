// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_cdp_tunnel.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <utility>

#include "base/json/json_writer.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"

namespace magican::edge {

namespace {

constexpr size_t kMaxTokenBytes = 160;

// CDP's own server error, which a local lane gets for a target it may not
// use (automation_session.cc AttachToTarget).
constexpr int kCdpServerError = -32000;

bool IsLearnedKey(std::string_view key) {
  return key == "targetId" || key == "openerId" || key == "sessionId";
}

void Rewrite(base::Value& value,
             const std::map<std::string, std::string, std::less<>>& table) {
  if (value.is_string()) {
    auto it = table.find(value.GetString());
    if (it != table.end()) {
      value = base::Value(it->second);
    }
    return;
  }
  if (base::DictValue* dict = value.GetIfDict()) {
    for (auto [key, child] : *dict) {
      Rewrite(child, table);
    }
    return;
  }
  if (base::ListValue* list = value.GetIfList()) {
    for (base::Value& child : *list) {
      Rewrite(child, table);
    }
  }
}

bool IsMethodToken(std::string_view method) {
  return !method.empty() && method.size() <= kMaxTokenBytes &&
         std::ranges::all_of(method, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '.' || c == '_' ||
                  c == '-';
         });
}

}  // namespace

HandleTable::HandleTable() = default;
HandleTable::~HandleTable() = default;

std::string HandleTable::HandleFor(std::string_view real) {
  if (auto known = to_handle_.find(real); known != to_handle_.end()) {
    return known->second;
  }
  if (to_real_.contains(real)) {
    // Already a handle of this table.
    return std::string(real);
  }
  std::string handle;
  do {
    std::array<uint8_t, 8> random;
    base::RandBytes(random);
    handle = base::StrCat({"mh-", base::HexEncodeLower(random)});
  } while (to_real_.contains(handle) || to_handle_.contains(handle));
  to_handle_.emplace(std::string(real), handle);
  to_real_.emplace(handle, std::string(real));
  order_.emplace_back(real);
  while (order_.size() > kMaxHandles) {
    auto oldest = to_handle_.find(order_.front());
    if (oldest != to_handle_.end()) {
      to_real_.erase(oldest->second);
      to_handle_.erase(oldest);
    }
    order_.pop_front();
  }
  return handle;
}

std::optional<std::string> HandleTable::RealFor(std::string_view handle) const {
  auto it = to_real_.find(handle);
  if (it == to_real_.end()) {
    return std::nullopt;
  }
  return it->second;
}

void HandleTable::Learn(const base::Value& value) {
  if (const base::DictValue* dict = value.GetIfDict()) {
    for (const auto [key, child] : *dict) {
      if (IsLearnedKey(key) && child.is_string() &&
          !child.GetString().empty()) {
        HandleFor(child.GetString());
      } else {
        Learn(child);
      }
    }
    return;
  }
  if (const base::ListValue* list = value.GetIfList()) {
    for (const base::Value& child : *list) {
      Learn(child);
    }
  }
}

void HandleTable::ToHandles(base::Value& value) {
  Learn(value);
  Rewrite(value, to_handle_);
}

void HandleTable::ToReal(base::Value& value) const {
  Rewrite(value, to_real_);
}

TunnelCommand::TunnelCommand() = default;
TunnelCommand::TunnelCommand(TunnelCommand&&) = default;
TunnelCommand& TunnelCommand::operator=(TunnelCommand&&) = default;
TunnelCommand::~TunnelCommand() = default;

base::expected<TunnelCommand, std::string_view> ParseTunnelCommand(
    const base::Value& payload) {
  const base::DictValue* dict = payload.GetIfDict();
  if (!dict) {
    return base::unexpected("invalid_browser_payload");
  }
  for (const auto [key, value] : *dict) {
    if (key != "target" && key != "target_id" && key != "method" &&
        key != "params") {
      return base::unexpected("invalid_browser_payload");
    }
  }
  const std::string* target = dict->FindString("target");
  const std::string* method = dict->FindString("method");
  const base::Value* target_id = dict->Find("target_id");
  if (!target || !method ||
      (target_id && !target_id->is_none() && !target_id->is_string())) {
    return base::unexpected("invalid_browser_payload");
  }
  // A missing params is {}; anything but an object is refused, null too.
  const base::Value* params = dict->Find("params");
  if (params && !params->is_dict()) {
    return base::unexpected("invalid_browser_params");
  }
  if (!IsMethodToken(*method)) {
    return base::unexpected("invalid_browser_method");
  }
  TunnelCommand command;
  command.method = *method;
  if (params) {
    command.params = params->GetDict().Clone();
  }
  if (*target == "browser") {
    return command;
  }
  if (*target != "page") {
    return base::unexpected("invalid_browser_target");
  }
  const std::string_view handle =
      target_id && target_id->is_string()
          ? base::TrimWhitespaceASCII(target_id->GetString(), base::TRIM_ALL)
          : std::string_view();
  if (handle.empty() || handle.size() > kMaxTokenBytes) {
    return base::unexpected("browser_target_required");
  }
  if (std::ranges::any_of(handle, [](char c) {
        return base::IsAsciiControl(c) || c == '/' || c == '?' || c == '#' ||
               c == '\\';
      })) {
    return base::unexpected("invalid_browser_target");
  }
  command.page = true;
  command.target = std::string(handle);
  return command;
}

base::Value ShapeCommandReply(base::DictValue reply, HandleTable& handles) {
  base::DictValue shaped;
  shaped.Set("id", 1);
  if (std::optional<base::Value> error = reply.Extract("error")) {
    shaped.Set("error", std::move(*error));
  } else if (std::optional<base::Value> result = reply.Extract("result")) {
    shaped.Set("result", std::move(*result));
  } else {
    shaped.Set("result", base::DictValue());
  }
  base::Value value(std::move(shaped));
  handles.ToHandles(value);
  return value;
}

base::Value UnknownTargetReply() {
  base::DictValue error;
  error.Set("code", kCdpServerError);
  error.Set("message", "invalid targetId");
  base::DictValue reply;
  reply.Set("id", 1);
  reply.Set("error", std::move(error));
  return base::Value(std::move(reply));
}

std::optional<base::Value> ShapeTargets(const base::DictValue& reply,
                                        HandleTable& handles) {
  const base::ListValue* infos =
      reply.FindListByDottedPath("result.targetInfos");
  if (!infos) {
    return std::nullopt;
  }
  base::ListValue targets;
  for (const base::Value& entry : *infos) {
    const base::DictValue* info = entry.GetIfDict();
    const std::string* target_id = info ? info->FindString("targetId") : nullptr;
    if (!target_id || target_id->empty()) {
      continue;
    }
    base::DictValue target;
    target.Set("id", handles.HandleFor(*target_id));
    for (const char* key : {"type", "title", "url"}) {
      if (const std::string* text = info->FindString(key)) {
        target.Set(key, *text);
      }
    }
    for (const char* key : {"attached", "attachable"}) {
      if (std::optional<bool> flag = info->FindBool(key)) {
        target.Set(key, *flag);
      }
    }
    targets.Append(std::move(target));
  }
  return base::Value(std::move(targets));
}

std::optional<base::Value> ShapeVersion(const base::DictValue& reply) {
  const base::DictValue* result = reply.FindDict("result");
  if (!result) {
    return std::nullopt;
  }
  base::DictValue version;
  for (const auto& [from, to] :
       std::initializer_list<std::pair<const char*, const char*>>{
           {"product", "Browser"},
           {"protocolVersion", "Protocol-Version"},
           {"userAgent", "User-Agent"}}) {
    if (const std::string* text = result->FindString(from)) {
      version.Set(to, *text);
    }
  }
  return base::Value(std::move(version));
}

RateWindow::RateWindow(size_t max, base::TimeDelta window)
    : max_(max), window_(window) {}

RateWindow::~RateWindow() = default;

bool RateWindow::Admit(base::TimeTicks now) {
  while (!admitted_.empty() && admitted_.front() <= now - window_) {
    admitted_.pop_front();
  }
  if (admitted_.size() >= max_) {
    return false;
  }
  admitted_.push_back(now);
  return true;
}

ReplayCache::ReplayCache() = default;
ReplayCache::~ReplayCache() = default;

std::optional<base::Value> ReplayCache::Find(std::string_view key,
                                             std::string_view operation,
                                             std::string_view payload) const {
  for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
    if (it->key == key) {
      if (it->operation == operation && it->payload == payload) {
        return it->outcome.Clone();
      }
      return std::nullopt;
    }
  }
  return std::nullopt;
}

void ReplayCache::Store(std::string_view key,
                        std::string_view operation,
                        std::string_view payload,
                        const base::Value& outcome) {
  if (key.empty()) {
    return;
  }
  std::optional<std::string> json = base::WriteJson(outcome);
  if (!json || json->size() > kMaxEntryBytes) {
    return;
  }
  std::erase_if(entries_, [key](const Entry& entry) { return entry.key == key; });
  entries_.push_back(Entry{std::string(key), std::string(operation),
                           std::string(payload), outcome.Clone()});
  while (entries_.size() > kMaxEntries) {
    entries_.pop_front();
  }
}

}  // namespace magican::edge
