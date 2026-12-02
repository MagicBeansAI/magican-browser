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

// The session-level methods whose `frameId` param names a frame.
bool HasFrameParam(std::string_view method) {
  return method == "Page.navigate" || method == "Page.createIsolatedWorld" ||
         method == "Page.getResourceContent" ||
         method == "Page.setDocumentContent" ||
         method == "Page.searchInResource" || method == "DOM.getFrameOwner" ||
         method == "Accessibility.getFullAXTree" ||
         method == "Accessibility.getRootAXNode" ||
         method == "Storage.getStorageKeyForFrame";
}

// A routing field that must name a target: a handle of this lane.
bool MapTarget(base::DictValue& dict,
               std::string_view key,
               const HandleTable& handles) {
  const base::Value* value = dict.Find(key);
  if (!value) {
    return true;
  }
  const std::string* handle = value->GetIfString();
  std::optional<std::string> real =
      handle ? handles.RealFor(*handle) : std::nullopt;
  if (!real) {
    return false;
  }
  dict.Set(key, std::move(*real));
  return true;
}

// A field that may be a handle (a session, or a main frame's alias); left
// as it is otherwise.
void MapIfHandle(base::DictValue& dict,
                 std::string_view key,
                 const HandleTable& handles) {
  const std::string* value = dict.FindString(key);
  if (!value) {
    return;
  }
  if (std::optional<std::string> real = handles.RealFor(*value)) {
    dict.Set(key, std::move(*real));
  }
}

// Outbound: a routing ID that becomes a handle, minted.
void Mint(base::DictValue& dict, std::string_view key, HandleTable& handles) {
  const std::string* value = dict.FindString(key);
  if (value && !value->empty()) {
    dict.Set(key, handles.HandleFor(*value));
  }
}

// Outbound: a frame ID that is a known target's (a main frame) becomes that
// target's handle; any other frame ID stays.
void Alias(base::DictValue& dict,
           std::string_view key,
           const HandleTable& handles) {
  const std::string* value = dict.FindString(key);
  if (!value) {
    return;
  }
  if (std::optional<std::string> handle = handles.KnownHandleFor(*value)) {
    dict.Set(key, std::move(*handle));
  }
}

void TranslateTargetInfo(base::DictValue* info, HandleTable& handles) {
  if (info) {
    Mint(*info, "targetId", handles);
    Mint(*info, "openerId", handles);
  }
}

// Page.FrameTree / Page.FrameResourceTree: {frame: {id, parentId}, childFrames}.
void TranslateFrameTree(base::DictValue* tree, const HandleTable& handles) {
  if (!tree) {
    return;
  }
  if (base::DictValue* frame = tree->FindDict("frame")) {
    Alias(*frame, "id", handles);
    Alias(*frame, "parentId", handles);
  }
  if (base::ListValue* children = tree->FindList("childFrames")) {
    for (base::Value& child : *children) {
      TranslateFrameTree(child.GetIfDict(), handles);
    }
  }
}

// DOM.Node: frameId, and the nodes it nests.
void TranslateDomNode(base::DictValue* node, const HandleTable& handles) {
  if (!node) {
    return;
  }
  Alias(*node, "frameId", handles);
  for (const char* key : {"contentDocument", "templateContent",
                          "importedDocument"}) {
    TranslateDomNode(node->FindDict(key), handles);
  }
  for (const char* key :
       {"children", "shadowRoots", "pseudoElements", "distributedNodes"}) {
    if (base::ListValue* list = node->FindList(key)) {
      for (base::Value& child : *list) {
        TranslateDomNode(child.GetIfDict(), handles);
      }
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
  // Past the cap the oldest unpinned ID goes; pinned ones (at most one per
  // running call) stay even if that leaves the table over by a few.
  while (order_.size() > kMaxHandles) {
    auto oldest = std::ranges::find_if(order_, [this](const std::string& id) {
      return !pins_.contains(id);
    });
    if (oldest == order_.end()) {
      break;
    }
    if (auto mapped = to_handle_.find(*oldest); mapped != to_handle_.end()) {
      to_real_.erase(mapped->second);
      to_handle_.erase(mapped);
    }
    order_.erase(oldest);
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

void HandleTable::Pin(std::string_view real) {
  if (to_handle_.contains(real)) {
    auto [it, inserted] = pins_.try_emplace(std::string(real), 0);
    ++it->second;
  }
}

void HandleTable::Unpin(std::string_view real) {
  auto it = pins_.find(real);
  if (it != pins_.end() && --it->second <= 0) {
    pins_.erase(it);
  }
}

std::optional<std::string> HandleTable::KnownHandleFor(
    std::string_view real) const {
  auto it = to_handle_.find(real);
  if (it == to_handle_.end()) {
    return std::nullopt;
  }
  return it->second;
}

bool TranslateParams(std::string_view method,
                     bool browser_level,
                     base::DictValue& params,
                     const HandleTable& handles) {
  if (browser_level) {
    if (method == "Target.attachToTarget" || method == "Target.closeTarget" ||
        method == "Target.activateTarget" ||
        method == "Target.detachFromTarget") {
      MapIfHandle(params, "sessionId", handles);
      return MapTarget(params, "targetId", handles);
    }
    return true;
  }
  if (method == "Target.getTargetInfo") {
    return MapTarget(params, "targetId", handles);
  }
  if (HasFrameParam(method)) {
    MapIfHandle(params, "frameId", handles);
  }
  return true;
}

void TranslateResult(std::string_view method,
                     bool browser_level,
                     base::DictValue& result,
                     HandleTable& handles) {
  if (browser_level) {
    if (method == "Target.getTargets") {
      if (base::ListValue* infos = result.FindList("targetInfos")) {
        for (base::Value& info : *infos) {
          TranslateTargetInfo(info.GetIfDict(), handles);
        }
      }
    } else if (method == "Target.createTarget") {
      Mint(result, "targetId", handles);
    } else if (method == "Target.attachToTarget") {
      Mint(result, "sessionId", handles);
    }
    return;
  }
  if (method == "Target.getTargetInfo") {
    TranslateTargetInfo(result.FindDict("targetInfo"), handles);
  } else if (method == "Page.getFrameTree" ||
             method == "Page.getResourceTree") {
    TranslateFrameTree(result.FindDict("frameTree"), handles);
  } else if (method == "Page.navigate") {
    Alias(result, "frameId", handles);
  } else if (method == "DOM.getDocument") {
    TranslateDomNode(result.FindDict("root"), handles);
  } else if (method == "DOM.describeNode") {
    TranslateDomNode(result.FindDict("node"), handles);
  } else if (method == "DOM.getFlattenedDocument") {
    if (base::ListValue* nodes = result.FindList("nodes")) {
      for (base::Value& node : *nodes) {
        TranslateDomNode(node.GetIfDict(), handles);
      }
    }
  } else if (method == "DOMSnapshot.captureSnapshot") {
    // DocumentSnapshot.frameId is an index into `strings` (X3 r2 I3). The
    // primary frame's ID is its target's, so every string equal to a known
    // target ID becomes the handle: the real ID never leaves, even where
    // other snapshot data shares the string.
    if (base::ListValue* strings = result.FindList("strings")) {
      for (base::Value& entry : *strings) {
        if (!entry.is_string()) {
          continue;
        }
        if (std::optional<std::string> handle =
                handles.KnownHandleFor(entry.GetString())) {
          entry = base::Value(std::move(*handle));
        }
      }
    }
  } else if (method == "DOMSnapshot.getSnapshot") {
    // The deprecated shape: DOMNode.frameId as a string.
    if (base::ListValue* nodes = result.FindList("domNodes")) {
      for (base::Value& node : *nodes) {
        if (base::DictValue* dict = node.GetIfDict()) {
          Alias(*dict, "frameId", handles);
        }
      }
    }
  } else if (base::StartsWith(method, "Accessibility.")) {
    // AXNode.frameId, on every accessibility method that returns nodes.
    if (base::DictValue* node = result.FindDict("node")) {
      Alias(*node, "frameId", handles);
    }
    if (base::ListValue* nodes = result.FindList("nodes")) {
      for (base::Value& node : *nodes) {
        if (base::DictValue* dict = node.GetIfDict()) {
          Alias(*dict, "frameId", handles);
        }
      }
    }
  }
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

base::Value ShapeCommandReply(std::string_view method,
                              bool browser_level,
                              base::DictValue reply,
                              HandleTable& handles) {
  base::DictValue shaped;
  shaped.Set("id", 1);
  if (std::optional<base::Value> error = reply.Extract("error")) {
    shaped.Set("error", std::move(*error));
  } else {
    std::optional<base::Value> result = reply.Extract("result");
    base::DictValue dict;
    if (result && result->is_dict()) {
      dict = std::move(*result).TakeDict();
    }
    TranslateResult(method, browser_level, dict, handles);
    shaped.Set("result", std::move(dict));
  }
  return base::Value(std::move(shaped));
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
