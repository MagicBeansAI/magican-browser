// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/purposes/cluster_loose_tabs.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

#include "base/containers/flat_map.h"
#include "base/containers/flat_set.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/tab_group_sync/tab_group_sync_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/grit/generated_resources.h"
#include "components/saved_tab_groups/public/tab_group_sync_service.h"
#include "components/sessions/core/session_id.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "net/base/ip_address.h"
#include "net/base/url_util.h"
#include "ui/base/l10n/l10n_util.h"
#include "url/gurl.h"

namespace magican::purposes {
namespace {

constexpr size_t kMaxTabs = 100;
constexpr size_t kMaxTitleBytes = 256;
constexpr size_t kMaxReplyBytes = 4096;
constexpr char kClusterPath[] = "/api/magician/v2/browser/tabs/cluster";

struct Candidate {
  tabs::TabHandle tab;
  int64_t navigation_id;
};

base::flat_set<SessionID>& InFlight() {
  static base::NoDestructor<base::flat_set<SessionID>> windows;
  return *windows;
}

struct PendingFiling {
  std::vector<Candidate> candidates;
  base::OnceClosure on_settled;
};

base::flat_map<SessionID, PendingFiling>& HeldFilings() {
  static base::NoDestructor<base::flat_map<SessionID, PendingFiling>> held;
  return *held;
}

bool& FilingIsHeldForTest() {
  static bool held = false;
  return held;
}

bool TabStripIsEditable(const TabStripModel& strip) {
  return strip.delegate()->IsTabStripEditable();
}

bool CanInclude(tabs::TabInterface& tab) {
  return IsLooseTabEligible(tab) &&
         net::IsCanonicalizedHostCompliant(
             tab.GetContents()->GetLastCommittedURL().host());
}

std::optional<LooseTabClusters> FetchClusters(base::ListValue entries) {
  const size_t count = entries.size();
  const auto origin = edge::ReadSelectedSettingsEngine();
  net::IPAddress address;
  if (!origin || !origin->has_port() ||
      !address.AssignFromIPLiteral(origin->HostNoBrackets()) ||
      !address.IsLoopback()) {
    return std::nullopt;
  }
  const auto selected = credential::ParseApiOrigin(origin->spec());
  auto body =
      base::WriteJson(base::DictValue().Set("tabs", std::move(entries)));
  if (!selected || !body) {
    return std::nullopt;
  }
  auto request = base::DictValue()
                     .Set("method", "POST")
                     .Set("url", origin->Resolve(kClusterPath).spec())
                     .Set("read_session", true)
                     .Set("read_setup", false)
                     .Set("headers", base::DictValue().Set("content-type",
                                                           "application/json"))
                     .Set("body", std::move(*body));
  auto sessions = credential::CreateLoginKeychain();
  auto transport = credential::CreateDirectLoopbackUrlSessionTransport();
  auto reply =
      base::JSONReader::ReadDict(credential::HandlePageBrokerFetch(
                                     request, *selected, *sessions, *transport),
                                 base::JSON_PARSE_RFC);
  if (!reply || !reply->FindBool("ok").value_or(false) ||
      reply->FindInt("status") != 200 || reply->contains("body_encoding") ||
      edge::ReadSelectedSettingsEngine() != origin) {
    return std::nullopt;
  }
  const auto* response = reply->FindString("body");
  return response ? ParseLooseTabClusters(*response, count) : std::nullopt;
}

void ApplyClusters(SessionID session,
                   std::vector<Candidate> candidates,
                   base::OnceClosure on_settled,
                   std::optional<LooseTabClusters> clusters) {
  InFlight().erase(session);
  base::ScopedClosureRunner settled(std::move(on_settled));
  auto* window =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(session);
  if (!clusters || !window || !CanWritePurposes(*window->GetProfile())) {
    return;
  }
  auto* strip = window->GetTabStripModel();
  if (!strip || !strip->SupportsTabGroups() || !TabStripIsEditable(*strip)) {
    return;
  }
  auto* service =
      tab_groups::TabGroupSyncServiceFactory::GetForProfile(strip->profile());
  for (const auto& members : *clusters) {
    std::vector<int> indices;
    for (size_t i : members) {
      const auto& candidate = candidates[i];
      auto* tab = candidate.tab.Get();
      if (!tab || tab->GetBrowserWindowInterface() != window ||
          !CanInclude(*tab) ||
          tab->GetContents()->GetPrimaryMainFrame()->GetNavigationId() !=
              candidate.navigation_id) {
        break;
      }
      const int index = strip->GetIndexOfTab(tab);
      if (index == TabStripModel::kNoTab) {
        break;
      }
      indices.push_back(index);
    }
    if (indices.size() != members.size()) {
      continue;
    }
    std::ranges::sort(indices);
    const auto group = strip->AddToNewGroup(indices);
    const auto saved = service->GetGroup(group);
    if (saved && service->SetLocalMagicanPurpose(
                     group, {tab_groups::TabGroupPurposeKind::kLoose,
                             saved->saved_guid().AsLowercaseString()})) {
      // Grey, never Chromium's next colour: driver hues are reserved in the
      // frame.
      const bool collapsed = strip->group_model()
                                 ->GetTabGroup(group)
                                 ->visual_data()
                                 ->is_collapsed();
      strip->ChangeTabGroupVisuals(
          group, tab_groups::TabGroupVisualData(
                     l10n_util::GetStringUTF16(IDS_MAGICAN_PURPOSE_LOOSE),
                     tab_groups::TabGroupColorId::kGrey, collapsed));
    }
  }
}

}  // namespace

std::optional<LooseTabClusters> ParseLooseTabClusters(std::string_view response,
                                                      size_t tab_count) {
  if (response.size() > kMaxReplyBytes || tab_count > kMaxTabs) {
    return std::nullopt;
  }
  auto decoded = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  const auto* groups = decoded ? decoded->FindList("groups") : nullptr;
  if (!groups || groups->size() > tab_count / 2) {
    return std::nullopt;
  }
  LooseTabClusters clusters;
  base::flat_set<size_t> seen;
  for (const auto& entry : *groups) {
    const auto* members = entry.GetIfList();
    if (!members || members->size() < 2 || members->size() > tab_count) {
      return std::nullopt;
    }
    std::vector<size_t> cluster;
    for (const auto& value : *members) {
      const auto index = value.GetIfInt();
      if (!index || *index < 0 || static_cast<size_t>(*index) >= tab_count ||
          !seen.insert(static_cast<size_t>(*index)).second) {
        return std::nullopt;
      }
      cluster.push_back(static_cast<size_t>(*index));
    }
    clusters.push_back(std::move(cluster));
  }
  return clusters;
}

std::string LooseFilingDeclineReason(const TabStripModel& strip) {
  auto* window = strip.delegate()->GetBrowserWindowInterface();
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetTabStripModel() != &strip) {
    return "Filing matches is unavailable in this window.";
  }
  if (InFlight().contains(window->GetSessionID())) {
    return "Filing matches is already in progress.";
  }
  if (!TabStripIsEditable(strip)) {
    return "The tab strip cannot be edited right now.";
  }
  if (!CanWritePurposes(*strip.profile())) {
    return "Filing matches is unavailable while purposes cannot be saved.";
  }
  size_t eligible = 0;
  for (auto* tab : *window->GetTabStripModel()) {
    if (CanInclude(*tab) && ++eligible == 2) {
      return std::string();
    }
  }
  return "Need at least two loose tabs to file.";
}

bool CanClusterLooseTabs(const TabStripModel& strip) {
  return LooseFilingDeclineReason(strip).empty();
}

void ClusterLooseTabs(TabStripModel& strip, base::OnceClosure on_settled) {
  if (!CanClusterLooseTabs(strip)) {
    return;
  }
  const auto session =
      strip.delegate()->GetBrowserWindowInterface()->GetSessionID();
  base::ListValue entries;
  std::vector<Candidate> candidates;
  for (auto* tab : strip) {
    if (!CanInclude(*tab)) {
      continue;
    }
    auto& contents = *tab->GetContents();
    std::string title = base::UTF16ToUTF8(contents.GetTitle());
    entries.Append(
        base::DictValue()
            .Set("title", base::TruncateUTF8ToByteSize(title, kMaxTitleBytes))
            .Set("host", contents.GetLastCommittedURL().host()));
    candidates.push_back(
        {tab->GetHandle(), contents.GetPrimaryMainFrame()->GetNavigationId()});
    if (candidates.size() == kMaxTabs) {
      break;
    }
  }
  InFlight().insert(session);
  if (FilingIsHeldForTest()) {
    HeldFilings().insert(std::make_pair(
        session, PendingFiling{std::move(candidates), std::move(on_settled)}));
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::WithBaseSyncPrimitives(),
       base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&FetchClusters, std::move(entries)),
      base::BindOnce(&ApplyClusters, session, std::move(candidates),
                     std::move(on_settled)));
}

void ClusterLooseTabs(TabStripModel& strip) {
  ClusterLooseTabs(strip, base::OnceClosure());
}

void HoldLooseFilingForTest(bool hold) {
  FilingIsHeldForTest() = hold;
}

void CompleteLooseFilingForTest(TabStripModel& strip,
                                std::optional<LooseTabClusters> clusters) {
  auto* window = strip.delegate()->GetBrowserWindowInterface();
  if (!window) {
    return;
  }
  const SessionID session = window->GetSessionID();
  auto& held = HeldFilings();
  auto it = held.find(session);
  if (it == held.end()) {
    return;
  }
  PendingFiling pending = std::move(it->second);
  held.erase(it);
  ApplyClusters(session, std::move(pending.candidates),
                std::move(pending.on_settled), std::move(clusters));
}

}  // namespace magican::purposes
