// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_EXTENSION_WORLDS_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_EXTENSION_WORLDS_H_

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/values.h"

namespace magican::automation {

// Keeps a scoped session out of extensions' content-script worlds on its
// tab. Blink reports every isolated world to untrusted sessions, extension
// worlds included (main_thread_debugger.cc:123-150), and nothing limits
// which context Runtime.evaluate {contextId}, DOM.resolveNode or
// callFunctionOn on an object of that world may run in. Code there can use
// the extension's chrome.storage and message its service worker, which the
// URL policy's refusal of chrome-extension:// pages (spec F3) is meant to
// prevent. One per attached tab.
class ExtensionWorlds {
 public:
  ExtensionWorlds();
  ExtensionWorlds(const ExtensionWorlds&) = delete;
  ExtensionWorlds& operator=(const ExtensionWorlds&) = delete;
  ~ExtensionWorlds();

  // Records extension contexts from Runtime events on `session_id` (the
  // tab's main session or an OOPIF child; each renderer numbers its own
  // contexts). Returns false if the event belongs to an extension world and
  // must not reach the client.
  bool OnEvent(const std::string& session_id,
               std::string_view method,
               const base::DictValue& params);

  // Whether a command names an extension world: a contextId,
  // executionContextId or uniqueContextId of one, or an objectId of an
  // object in one (V8 object ids are "<isolate>.<context>.<id>",
  // remote-object-id.cc:59-62), anywhere in its params.
  bool Targets(const std::string& session_id,
               const base::DictValue& params) const;

 private:
  bool IsExtensionContext(const std::set<int>& ids,
                          std::optional<int> id) const;
  bool ValueTargets(const std::set<int>& ids,
                    const base::Value& value,
                    std::string_view key) const;

  // Per session. V8 context ids are not reused within a renderer, so ids
  // stay recorded. Unique ids are global strings.
  std::map<std::string, std::set<int>> context_ids_;
  std::set<std::string> unique_ids_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_EXTENSION_WORLDS_H_
