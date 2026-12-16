// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_H_

#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/iroh/paired_pipe_target.h"

class Profile;
class ProfileManager;

namespace url {
class Origin;
}

namespace magican::edge {

inline constexpr char kEdgeSettingsHost[] = "magican-edge";
inline constexpr char kEdgeSettingsUrl[] = "chrome://magican-edge/";

// Band 3 installs one native provider on the browser sequence. Its snapshot
// and observer contain only selected engine state, never engine credentials.
class EdgeBrowserPlatform : public EdgeCredentialReader {
 public:
  virtual bool BrowserSelected() const;
  virtual std::optional<EdgeConfiguration> GetEdgeConfiguration(
      Profile& profile) = 0;
  virtual base::CallbackListSubscription WatchEdgeConfiguration(
      Profile& profile,
      base::RepeatingClosure changed) = 0;
};

void RegisterEdgeBrowserPlatform(std::unique_ptr<EdgeBrowserPlatform> platform);
void MaybeStartEdgeBrowser(ProfileManager& profiles);
base::ScopedClosureRunner OverrideEdgeBrowserForTesting(
    ProfileManager& profiles,
    std::unique_ptr<EdgeBrowserPlatform> platform);
EdgeService* GetEdgeSettingsService(Profile& profile);
base::DictValue GetPublicEdgeStatus(Profile& profile);

// Only native setup may ask to provision a missing device key.
void GetIrohDeviceIdentity(Profile& profile,
                           bool provision,
                           iroh::PipeSupervisor::IdentityReply reply);

// Called by the native pairing/route owner for an explicit iroh selection.
// The reach member must come from this pairing's authenticated response.
base::expected<void, iroh::PipeReachError> RefreshSelectedIrohPipe(
    Profile& profile,
    const base::DictValue& authenticated_reach,
    const iroh::PipePairingPin& pairing);
void StopSelectedIrohPipe(Profile& profile);
scoped_refptr<iroh::VerifiedPipeLease> GetSelectedIrohPipeLease(
    Profile& profile);

// Magican profile sync: the selected Edge profile's pipe access, whichever
// local profile is syncing (one device pairing per Mac). UI thread.
std::optional<EdgeSyncPipeAccess> GetSyncPipeAccess();
// The selected pairing for this owner; the test roster uses its first match.
std::optional<EdgeSyncPipeAccess> GetSelectedSyncPipeAccess(Profile& profile);

// UI sequence. A per-owner epoch of selected-installation authority, distinct
// from the URL and Workspace route. A withdrawal permanently retires work
// captured before it, even if the same installation is selected again.
struct SelectedInstallationVersion {
  uint64_t installation = 0;
  uint64_t route = 0;
  uint64_t session = 0;
  bool operator==(const SelectedInstallationVersion&) const = default;
};
SelectedInstallationVersion SelectedInstallationRevision(Profile& profile);
void InvalidateSelectedInstallation(Profile& profile);
// Runs only the short durable rename under producer and installation fences.
base::RepeatingCallback<bool(base::OnceCallback<bool()>)>
MakeSelectedInstallationCommitFence(Profile& profile,
                                    SelectedInstallationVersion expected);

// Every currently live paired pipe exposed by Edge, deduplicated by lease,
// device and workspace. Empty when no live paired route exists. UI thread.
std::vector<EdgeSyncPipeAccess> GetLiveSyncPipeAccesses();
// UI-thread fixture seam. The scoped override restores the production roster.
base::ScopedClosureRunner OverrideLiveSyncPipeAccessesForTesting(
    base::RepeatingCallback<std::vector<EdgeSyncPipeAccess>()> provider);

// The platform router forwards to the normal Desktop handler while Desktop
// owns Edge, or opens the fixed local Settings URL after browser handover.
// A launch with a required profile can stage a ticket only in that profile.
bool RouteEdgeEnrollmentFromOs(
    const GURL& link,
    base::OnceCallback<void(bool browser_owned, Profile*)> done,
    std::optional<base::WeakPtr<Profile>> required_profile = std::nullopt);

enum class PageEnrollmentRoute { kPassThrough, kShowSetup, kDiscard };
PageEnrollmentRoute RouteEdgeEnrollmentFromPage(Profile& profile,
                                                const GURL& link,
                                                const url::Origin* origin);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_BROWSER_H_
