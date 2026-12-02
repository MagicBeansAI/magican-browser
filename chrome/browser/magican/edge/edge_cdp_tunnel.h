// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_CDP_TUNNEL_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_CDP_TUNNEL_H_

#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"

// Gap 5's tunnel: the remote engine's legacy browser operations (Desktop
// edge_dispatch.rs `targets` and `command`) carried into one lane's scoped
// browser.sock session. Pure helpers, so the translation and the limits are
// unit tested on their own.
namespace magican::edge {

// Lane-relative handles for the real DevTools target and session IDs a lane
// sees. The remote engine only ever gets handles; a handle means nothing in
// another lane or after the lane ends. IDs enter only from protocol-defined
// routing fields (TranslateResult, ShapeTargets), never from page data, so
// page payloads can neither mint nor evict handles (X3 r1 I4).
class HandleTable {
 public:
  // At most this many IDs per lane; past it the oldest handle is forgotten
  // and then reads as unknown (a stale handle).
  static constexpr size_t kMaxHandles = 1024;

  HandleTable();
  HandleTable(const HandleTable&) = delete;
  HandleTable& operator=(const HandleTable&) = delete;
  ~HandleTable();

  // The handle for `real`, minting one.
  std::string HandleFor(std::string_view real);
  // The real ID behind `handle`, if it is one of this table's.
  std::optional<std::string> RealFor(std::string_view handle) const;

  // The handle already minted for `real`, without minting one.
  std::optional<std::string> KnownHandleFor(std::string_view real) const;

  // An in-flight call's target (X3 r3 I2): a pinned ID is never forgotten
  // for the cap, so its alias holds until the call's reply is shaped. Pins
  // count; each Pin needs one Unpin. Pinning an unknown ID does nothing.
  void Pin(std::string_view real);
  void Unpin(std::string_view real);

  size_t size() const { return to_handle_.size(); }

 private:
  std::map<std::string, std::string, std::less<>> to_handle_;
  std::map<std::string, std::string, std::less<>> to_real_;
  // Real IDs, oldest first, for the cap.
  std::deque<std::string> order_;
  std::map<std::string, int, std::less<>> pins_;
};

// The legacy `command` payload (Desktop edge_dispatch.rs BrowserCommand):
// {target: "browser" | "page", target_id?, method, params?}, nothing else.
struct TunnelCommand {
  TunnelCommand();
  TunnelCommand(TunnelCommand&&);
  TunnelCommand& operator=(TunnelCommand&&);
  ~TunnelCommand();

  bool page = false;
  // A target handle; set for "page".
  std::string target;
  std::string method;
  base::DictValue params;
};

// The error codes are the legacy dispatcher's.
base::expected<TunnelCommand, std::string_view> ParseTunnelCommand(
    const base::Value& payload);

// Schema-directed translation (X3 r1 I4): only routing fields CDP defines
// for `method` are touched, never page-authored data (Runtime.evaluate and
// callFunctionOn results, expressions, arguments).
//
// Inbound, the browser-level Target.attachToTarget, closeTarget,
// activateTarget and detachFromTarget `targetId` must be one of this lane's
// handles (false otherwise: the call names nothing the lane owns), and their
// `sessionId` maps back when it is one. On a page session, a `frameId`
// param of the frame methods that equals a target handle (a main frame's ID
// is its target's) maps back; other frame IDs pass as they are.
bool TranslateParams(std::string_view method,
                     bool browser_level,
                     base::DictValue& params,
                     const HandleTable& handles);
// Outbound: the Target methods' targetId, openerId and sessionId fields
// become handles (minted); frame ID fields of frame trees, navigation, DOM
// nodes, DOM snapshots (captureSnapshot's string table, whose entry the
// documents' frameId indexes) and accessibility nodes that equal a known
// target become its handle.
void TranslateResult(std::string_view method,
                     bool browser_level,
                     base::DictValue& result,
                     HandleTable& handles);

// The legacy `command` result: the CDP reply as {id: 1, result | error},
// without the session's sessionId, its routing fields translated
// (TranslateResult). An error passes as it is.
base::Value ShapeCommandReply(std::string_view method,
                              bool browser_level,
                              base::DictValue reply,
                              HandleTable& handles);
// What a local lane gets for a target it does not own, for a handle that
// names none of this lane's targets.
base::Value UnknownTargetReply();
// `targets`: the lane's scoped Target.getTargets as the legacy /json/list
// array ({id, type, title, url, attached?, attachable?}). No debugger URL.
// Null when the reply is an error.
std::optional<base::Value> ShapeTargets(const base::DictValue& reply,
                                        HandleTable& handles);
// `version`: Browser.getVersion as the legacy /json/version fields, without
// a debugger URL. Null when the reply is an error.
std::optional<base::Value> ShapeVersion(const base::DictValue& reply);

// At most `max` admissions in any `window`.
class RateWindow {
 public:
  RateWindow(size_t max, base::TimeDelta window);
  RateWindow(const RateWindow&) = delete;
  RateWindow& operator=(const RateWindow&) = delete;
  ~RateWindow();

  bool Admit(base::TimeTicks now);

 private:
  const size_t max_;
  const base::TimeDelta window_;
  std::deque<base::TimeTicks> admitted_;
};

// Completed outcomes by idempotency key, so a replay within the lane gets
// the prior outcome without repeating the action. A key matches only with
// the same operation and payload. Bounded in entries and bytes.
class ReplayCache {
 public:
  static constexpr size_t kMaxEntries = 16;
  static constexpr size_t kMaxEntryBytes = 256 * 1024;

  ReplayCache();
  ReplayCache(const ReplayCache&) = delete;
  ReplayCache& operator=(const ReplayCache&) = delete;
  ~ReplayCache();

  std::optional<base::Value> Find(std::string_view key,
                                  std::string_view operation,
                                  std::string_view payload) const;
  // Ignores an outcome over kMaxEntryBytes.
  void Store(std::string_view key,
             std::string_view operation,
             std::string_view payload,
             const base::Value& outcome);

 private:
  struct Entry {
    std::string key;
    std::string operation;
    std::string payload;
    base::Value outcome;
  };
  std::deque<Entry> entries_;
};

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_CDP_TUNNEL_H_
