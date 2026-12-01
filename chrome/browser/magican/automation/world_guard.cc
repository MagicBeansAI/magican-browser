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
constexpr char kChromeUntrustedOriginPrefix[] = "chrome-untrusted://";
constexpr char kChromeOriginPrefix[] = "chrome://";

// X2's overlay world (ISOLATED_WORLD_ID_MAGICAN_OVERLAY), by the stable name
// and origin it gives the world (contract v1 §7.2,
// design-X2-p1-overlay.md:19). It holds the overlay's action binding, so a
// lane must never name it.
constexpr char kOverlayWorldName[] = "MagicanAutomationOverlay";
constexpr char kOverlayWorldOrigin[] =
    "chrome-untrusted://magican-automation-overlay";

// P1-signals' page-signals world (chrome_isolated_world_ids.h:44,
// page_signals_agent.cc:206-212). It holds the privileged binding that forwards
// ring decisions from a WhatsApp page (magican.whatsappRing), so a lane
// owning such a tab must never name it (C1, 1 Dec 22:15; contract §7.2).
constexpr char kPageSignalsWorldName[] = "MagicanPageSignals";
constexpr char kPageSignalsWorldOrigin[] =
    "chrome-untrusted://magican-page-signals";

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
    const std::string* name = context->FindString("name");
    // Extension content-script worlds, Magican's overlay and page-signals
    // worlds, and every chrome:// or chrome-untrusted:// context are hidden
    // alike (C1, 1 Dec 00:05). A lane reaches only web pages (url_policy.cc)
    // and WebUI frames are refused (tab_attachment.cc), and a world a lane
    // creates takes the page's origin, so these origins can only be
    // Chrome's or Magican's own privileged worlds; X1's V8 predicate hides
    // chrome-untrusted:// the same way. The explicit overlay and
    // page-signals entries stay: they document the worlds, and their names
    // also catch a world whose origin was never set.
    const bool extension =
        (origin && (base::StartsWith(*origin, kExtensionOriginPrefix) ||
                    base::StartsWith(*origin, kChromeUntrustedOriginPrefix) ||
                    base::StartsWith(*origin, kChromeOriginPrefix) ||
                    base::StartsWith(*origin, kOverlayWorldOrigin) ||
                    base::StartsWith(*origin, kPageSignalsWorldOrigin))) ||
        (name &&
         (*name == kOverlayWorldName || *name == kPageSignalsWorldName));
    const std::string* unique = context->FindString("uniqueId");
    SessionContexts& contexts = sessions_[session_id];
    if (std::optional<int> id = context->FindInt("id")) {
      // An id may be reused by a new renderer: it takes its new meaning.
      if (extension) {
        contexts.allowed.erase(*id);
        contexts.extension.insert(*id);
      } else {
        contexts.extension.erase(*id);
        contexts.allowed.insert_or_assign(*id,
                                          unique ? *unique : std::string());
      }
    }
    if (unique) {
      (extension ? extension_unique_ : allowed_unique_).insert(*unique);
    }
    return !extension;
  }
  if (method == "Runtime.executionContextsCleared") {
    sessions_.erase(session_id);
    return true;
  }

  auto found = sessions_.find(session_id);
  SessionContexts* contexts =
      found == sessions_.end() ? nullptr : &found->second;
  auto is_allowed = [contexts](std::optional<int> id) {
    return id && contexts && contexts->allowed.contains(*id);
  };
  if (method == "Runtime.executionContextDestroyed") {
    std::optional<int> id = params.FindInt("executionContextId");
    const std::string* unique = params.FindString("executionContextUniqueId");
    const bool extension =
        (id && contexts && contexts->extension.contains(*id)) ||
        (unique && extension_unique_.contains(*unique));
    if (id && contexts) {
      contexts->allowed.erase(*id);
      contexts->extension.erase(*id);
    }
    return !extension;
  }
  // Events that belong to one context reach the client only for allowed
  // ones: an unknown context may be an extension world not yet reported.
  // consoleAPICalled and bindingCalled always name one (a stored message of
  // a destroyed context replays with id 0, never allowed). An exception of
  // a destroyed context replays with no id at all, keeping its text, URL and
  // stack (v8-console-message.cc:373, 564-570), so one that names no context
  // is dropped too.
  if (method == "Runtime.consoleAPICalled" ||
      method == "Runtime.bindingCalled") {
    std::optional<int> id = params.FindInt("executionContextId");
    return !id || is_allowed(id);
  }
  if (method == "Runtime.exceptionThrown") {
    return is_allowed(
        params.FindIntByDottedPath("exceptionDetails.executionContextId"));
  }
  if (method == "Runtime.inspectRequested") {
    const std::string* object_id =
        params.FindStringByDottedPath("object.objectId");
    return object_id && is_allowed(ContextOfObjectId(*object_id));
  }
  return true;
}

void WorldGuard::OnIsolatedWorldCreated(const std::string& session_id,
                                        const base::DictValue& result) {
  if (std::optional<int> id = result.FindInt("executionContextId")) {
    SessionContexts& contexts = sessions_[session_id];
    if (!contexts.extension.contains(*id)) {
      // Keeps a uniqueId its event may already have reported.
      contexts.allowed.try_emplace(*id);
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
  // objectId, and promiseObjectId, prototypeObjectId, errorObjectId and any
  // other object-id parameter.
  if (key == "objectId" || base::EndsWith(key, "ObjectId")) {
    if (!value.is_string()) {
      return false;
    }
    std::optional<int> context = ContextOfObjectId(value.GetString());
    return context && contexts && contexts->allowed.contains(*context);
  }
  return true;
}

// Only the selectors present are checked. A Runtime.evaluate that names no
// context is allowed on purpose: V8 runs it in the target's default context
// (ensureDefaultContextInGroup, v8-runtime-agent-impl.cc:233-240), which
// Blink resolves to the frame's main world (main_thread_debugger.cc:288-312),
// never an extension, overlay or other isolated world. Lanes are meant to
// script the page, as agent-browser's eval does (C1 disposition of swap r2,
// 1 Dec 19:45). Other selector-less commands keep their own CDP semantics
// (Runtime.addBinding, for one, applies to every world; accepted earlier).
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

void WorldGuard::PinToUniqueContext(const std::string& session_id,
                                    std::string_view method,
                                    base::DictValue& params) const {
  const char* key = nullptr;
  if (method == "Runtime.evaluate") {
    key = "contextId";
  } else if (method == "Runtime.callFunctionOn") {
    key = "executionContextId";
  } else {
    return;
  }
  std::optional<int> id = params.FindInt(key);
  auto found = sessions_.find(session_id);
  if (!id || found == sessions_.end()) {
    return;
  }
  auto context = found->second.allowed.find(*id);
  if (context == found->second.allowed.end() || context->second.empty()) {
    return;
  }
  params.Remove(key);
  params.Set("uniqueContextId", context->second);
}

}  // namespace magican::automation
