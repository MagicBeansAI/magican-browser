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
// An allowlist, per session: a command may name only contexts this session
// saw reported with a non-extension origin, or created itself with
// Page.createIsolatedWorld. Anything unknown, malformed or not an integer is
// refused, so a context whose event has not arrived fails closed. V8 numbers
// contexts per renderer process from 1 (v8-inspector-impl.cc:71, 297), so an
// id is reused after a cross-process navigation: ids move between the sets
// when re-reported, leave on executionContextDestroyed, and all go on
// executionContextsCleared. The session keeps Runtime enabled on scoped
// sessions (Runtime.disable is a no-op), so these events keep coming. Code-
// running commands that name an integer id (Runtime.evaluate,
// callFunctionOn) are rewritten to the context's uniqueContextId, so a
// command content replays into a new renderer (devtools_session.cc:244-276)
// fails instead of landing in another world. compileScript and runScript,
// which cannot be pinned, are denied to scoped sessions (cookie_scope.cc).
// Runtime events are forwarded only for allowed contexts. One per attached
// tab.
//
// Documented residual (C1 decision, 1 Dec 21:40): extension script URLs
// (chrome-extension://<id>/...) still reach a lane in stacks and locations
// of events this class does not filter: Network.requestWillBeSent's
// initiator.stack, Log.entryAdded, Audits.issueAdded, and main-world
// Runtime.consoleAPICalled stacks with content-script frames. That tells a
// lane which extensions are installed, and gives it no capability: the URL
// policy refuses chrome-extension:// pages, this class and X1's V8 fence
// keep lanes out of extension worlds, and Profiler.* is refused. Scrubbing
// would break stacks agents use to debug pages. Revisit if a capability
// ever follows from an id (out/proposal-C2-extension-url-scrub.md).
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

  // Whether every contextId, executionContextId, uniqueContextId and object
  // id (objectId, and any key ending in ObjectId) anywhere in `params` names
  // an allowed context of `session_id`.
  bool Allows(const std::string& session_id,
              const base::DictValue& params) const;

  // For an allowed command: Runtime.evaluate {contextId} and
  // Runtime.callFunctionOn {executionContextId} name the context by its
  // uniqueContextId instead, when it is known.
  void PinToUniqueContext(const std::string& session_id,
                          std::string_view method,
                          base::DictValue& params) const;

 private:
  struct SessionContexts {
    SessionContexts();
    ~SessionContexts();
    // Allowed context id -> its uniqueId (empty when not reported yet, as
    // for an isolated world known only from its creation reply).
    std::map<int, std::string> allowed;
    std::set<int> extension;
  };

  bool ValueAllowed(const SessionContexts* contexts,
                    const base::Value& value,
                    std::string_view key) const;

  std::map<std::string, SessionContexts> sessions_;
  // Unique ids are random strings, global across renderers.
  std::set<std::string> allowed_unique_;
  std::set<std::string> extension_unique_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_WORLD_GUARD_H_
