// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_WORLD_GUARD_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_WORLD_GUARD_H_

#include <map>
#include <set>
#include <string>
#include <string_view>

#include "base/values.h"

namespace magican::automation {

// Keeps a scoped session out of extensions' content-script worlds on its
// tab. Blink reports every isolated world to untrusted sessions, extension
// worlds included (main_thread_debugger.cc:123-150), and V8 runs
// Runtime.evaluate {contextId}, callFunctionOn on an object id and
// DOM.resolveNode {executionContextId} in whatever context they name, with
// or without Runtime.enable. Code there can use the extension's
// chrome.storage and message its service worker, which the URL policy's
// refusal of chrome-extension:// pages (spec F3) is meant to prevent.
//
// An allowlist, per session (each renderer numbers its own contexts): a
// command may name only contexts this session saw reported with a
// non-extension origin, or created itself with Page.createIsolatedWorld.
// Anything unknown, malformed or not an integer is refused, so a context
// whose event has not arrived, or was never sent (Runtime disabled), fails
// closed. Extension worlds' own events are hidden. One per attached tab.
class WorldGuard {
 public:
  WorldGuard();
  WorldGuard(const WorldGuard&) = delete;
  WorldGuard& operator=(const WorldGuard&) = delete;
  ~WorldGuard();

  // An event from the tab on `session_id`. Records contexts; returns false
  // if the event belongs to an extension world and must not reach the
  // client.
  bool OnEvent(const std::string& session_id,
               std::string_view method,
               const base::DictValue& params);

  // A Page.createIsolatedWorld reply on `session_id`: its world may be
  // named.
  void OnIsolatedWorldCreated(const std::string& session_id,
                              const base::DictValue& result);

  // Whether every contextId, executionContextId, uniqueContextId and
  // objectId anywhere in `params` names an allowed context of `session_id`.
  bool Allows(const std::string& session_id,
              const base::DictValue& params) const;

 private:
  struct SessionContexts {
    SessionContexts();
    ~SessionContexts();
    std::set<int> allowed;
    std::set<int> extension;
  };

  bool ValueAllowed(const SessionContexts* contexts,
                    const base::Value& value,
                    std::string_view key) const;

  // V8 context ids are not reused within a renderer, so ids stay recorded.
  std::map<std::string, SessionContexts> sessions_;
  // Unique ids are random strings, global across renderers.
  std::set<std::string> allowed_unique_;
  std::set<std::string> extension_unique_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_WORLD_GUARD_H_
