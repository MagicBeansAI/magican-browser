// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace magican::automation {

// A tab, as the raw value of its tabs::TabHandle. Ownership is keyed on the
// tab, never on a DevTools targetId (spec §2.3).
using TabKey = int32_t;

// Who may drive a tab (spec §2.6, G1).
enum class Control {
  kAgent,
  kUser,
};

// Browser-wide lane state, the C++ home of magicutor's THREAD_* statics
// (cdp_proxy.rs:44-153). Lanes are magician thread ids. Several connections
// of one lane share it (spec §4.1). UI thread only.
class LaneRegistry {
 public:
  LaneRegistry();
  LaneRegistry(const LaneRegistry&) = delete;
  LaneRegistry& operator=(const LaneRegistry&) = delete;
  ~LaneRegistry();

  // O1: a tab the lane created. Idempotent. Created tabs start under agent
  // control. Returns false, changing nothing, if another lane owns the tab.
  bool Own(const std::string& lane, TabKey tab);

  // O2: an existing owner tab bound to the lane. It is owned and survives
  // CloseLane. It starts under agent control like a created tab: nothing in
  // the browser can hand control back yet (G1, G2 is a TODO per SD7).
  // Binding is exclusive: returns false, changing nothing, if another lane
  // owns the tab, so two runs never drive one tab (hunt-X1-cdp-policy).
  bool Bind(const std::string& lane, TabKey tab);

  // O3: `popup` was opened by `opener`. If a lane owns the opener, that lane
  // owns the popup too, under the opener's control. Returns the claiming
  // lane.
  std::optional<std::string> ClaimPopup(TabKey opener, TabKey popup);

  // O7: the tab is gone. Ownership ends on destruction, not on detach.
  void DropTab(TabKey tab);

  // O5: an empty owned set fails closed.
  bool IsOwned(const std::string& lane, TabKey tab) const;

  // Sorted.
  std::vector<TabKey> OwnedTabs(const std::string& lane) const;
  std::optional<TabKey> BoundTab(const std::string& lane) const;
  std::optional<std::string> LaneOf(TabKey tab) const;

  // Live connections of a lane (cdp_proxy.rs:1115-1129).
  void AddConnection(const std::string& lane);
  // Returns the connections left.
  int RemoveConnection(const std::string& lane);
  int LiveConnections(const std::string& lane) const;

  // G1: std::nullopt for tabs no lane owns. The user-control gate (G3)
  // applies only to owned tabs.
  std::optional<Control> GetControl(TabKey tab) const;
  void SetControl(TabKey tab, Control control);

  struct CloseResult {
    CloseResult();
    CloseResult(const CloseResult&);
    CloseResult& operator=(const CloseResult&);
    ~CloseResult();

    std::optional<TabKey> bound_tab;
    // Tabs the caller should close: owned tabs except the bound one and any
    // the user holds, or none when keep_tabs is set (cdp_proxy.rs:745-817).
    std::vector<TabKey> to_close;
    // Every tab the lane owned, including the bound one.
    std::vector<TabKey> owned;
  };

  // O10: releases the lane's tabs and returns what to close. Handed-off,
  // bound and user-held tabs leave the lane at once; tabs to close stay
  // owned until the caller drops them (DropTab once their close went out),
  // so a close that could not be requested can be retried. The lane's
  // live-connection count is kept: a connection may still be open.
  CloseResult CloseLane(const std::string& lane, bool keep_tabs);

 private:
  struct Lane {
    Lane();
    Lane(const Lane&);
    Lane& operator=(const Lane&);
    ~Lane();

    std::set<TabKey> owned;
    std::optional<TabKey> bound;
    int live_connections = 0;
  };

  Lane* FindLane(const std::string& lane);
  const Lane* FindLane(const std::string& lane) const;

  std::map<std::string, Lane> lanes_;
  std::map<TabKey, Control> control_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_
