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
// another lane or after the lane ends.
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

  // Outbound: learns the IDs under the keys "targetId", "openerId" and
  // "sessionId" at any depth, then replaces every string that is exactly a
  // known real ID with its handle (so a main frame's frameId, which equals
  // its target ID, becomes the same handle).
  void ToHandles(base::Value& value);
  // Inbound: replaces every string that is exactly one of this table's
  // handles with its real ID. Other strings, a foreign lane's handles
  // included, stay as they are and name nothing the lane owns.
  void ToReal(base::Value& value) const;

  size_t size() const { return to_handle_.size(); }

 private:
  void Learn(const base::Value& value);

  std::map<std::string, std::string, std::less<>> to_handle_;
  std::map<std::string, std::string, std::less<>> to_real_;
  // Real IDs, oldest first, for the cap.
  std::deque<std::string> order_;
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

// The legacy `command` result: the CDP reply as {id: 1, result | error},
// without the session's sessionId, IDs replaced by handles.
base::Value ShapeCommandReply(base::DictValue reply, HandleTable& handles);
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
