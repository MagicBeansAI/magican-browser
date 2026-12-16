// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_SERVICE_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/edge/edge_browser_control.h"
#include "chrome/browser/magican/edge/edge_enrollment.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "chrome/browser/magican/edge/edge_pipe.h"
#include "chrome/browser/magican/edge/edge_protocol.h"
#include "components/streaming_client/streaming_websocket_client.h"

class PrefService;
class Profile;

namespace network {
class SimpleURLLoader;
namespace mojom {
class URLLoaderFactory;
}
}

namespace magican::edge {

// Implemented by P2-host band 3. This is the already-authorized read for the
// legacy service ai.magicbeans.magican.desktop.edge and its origin-keyed
// account. Background reads must return absent without prompting.
class EdgeCredentialReader {
 public:
  using Callback = base::OnceCallback<void(std::optional<std::string>)>;
  using MutationCallback = base::OnceCallback<void(bool)>;

  virtual ~EdgeCredentialReader() = default;
  virtual void ReadAuthorizedEdgeProfile(GURL origin, Callback reply) = 0;
  // Explicit trusted Settings action. Only this operation (or a confirmed
  // mutation) may request Keychain authorization.
  virtual void RetryEdgeProfileAuthorization(GURL origin, Callback reply) = 0;
  virtual void ReadAuthorizedEdgeWorkspaceProfile(GURL,
                                                   std::string,
                                                   std::string,
                                                   Callback reply) {
    std::move(reply).Run(std::nullopt);
  }
  virtual void StoreEdgeProfile(GURL origin,
                                std::string profile_json,
                                MutationCallback reply) = 0;
  // A secondary Workspace enrollment must not replace the active pairing.
  virtual void StoreEdgeWorkspaceProfile(GURL, std::string,
                                         MutationCallback reply) {
    std::move(reply).Run(false);
  }
  // Only used for an explicit Settings revocation. The provider validates
  // the account and origin as a current engine session.
  virtual void ReadAuthorizedEngineBearer(GURL origin, Callback reply) = 0;
  // Remove the legacy item only if its stored device matches device_id.
  virtual void DeleteEdgeProfile(GURL origin,
                                 std::string device_id,
                                 MutationCallback reply) = 0;
};

// Populated by the selected normal automation profile's settings and host
// services. Capability discovery and Keychain authorization belong to their
// owners. This service accepts snapshots and never creates either owner file.
struct EdgeConfiguration {
  base::FilePath runtime_root;
  GURL origin;
  uint64_t credential_revision;
  // Producer revisions sampled with the native authenticated snapshot.
  std::optional<uint64_t> settings_route_revision;
  std::optional<uint64_t> engine_session_generation;
  bool engine_session_active;
  std::vector<std::string> cua_operations;
  bool messages_available;
  scoped_refptr<iroh::VerifiedPipeLease> pipe_lease;
  std::optional<base::FilePath> private_run_dir_for_testing;

  bool operator==(const EdgeConfiguration&) const = default;
};

// Magican profile sync on the device pipe (chrome/browser/magican/sync): the
// live lease and the paired device's credential, so a sync request can pass
// the pipe's per-request device check. Native code only: never logged, never
// written anywhere. One device pairing covers every opted-in profile on this
// Mac (C1 ruling).
struct EdgeSyncPipeAccess {
  EdgeSyncPipeAccess();
  EdgeSyncPipeAccess(const EdgeSyncPipeAccess&);
  EdgeSyncPipeAccess& operator=(const EdgeSyncPipeAccess&);
  ~EdgeSyncPipeAccess();

  scoped_refptr<iroh::VerifiedPipeLease> lease;
  GURL engine_origin;
  // Filled by the browser owner when this access is shared across profiles.
  base::FilePath owner_profile_path;
  // Scope of the enrollment credential carried by this exact pipe.
  std::string principal;
  std::string workspace;
  std::string device_id;
  std::string bearer;
};

// The band-3 integration owns one instance per selected normal automation
// profile. Configure on settings, credential, or host readiness changes.
// Destruction or Configure(std::nullopt) cancels the socket and local calls.
class EdgeService final
    : private streaming_client::StreamingWebSocketClient::Delegate {
 public:
  using PipeOpener =
      base::RepeatingCallback<base::expected<void, iroh::PipeReachError>(
          const base::DictValue&,
          const iroh::PipePairingPin&)>;

  // Without `browser_environment` the service never offers browser.control.
  EdgeService(EdgeCredentialReader& credentials,
              network::NetworkContextGetter context,
              scoped_refptr<network::SharedURLLoaderFactory> host_factory,
              PrefService* prefs = nullptr,
              ::Profile* browser_profile = nullptr,
              PipeOpener pipe_opener = {},
              std::unique_ptr<EdgeBrowserControl::Environment>
                  browser_environment = nullptr);
  ~EdgeService() override;

  void Configure(std::optional<EdgeConfiguration> configuration);
  bool IsRemoteBrowserControlAllowed() const;
  bool SetRemoteBrowserControlAllowed(std::string_view expected_workspace,
                                      std::string_view expected_device,
                                      bool allowed);

  // Whether this browser can open the peer-to-peer route at all, apart from
  // whether the engine advertises it. macOS runs the signed iroh helper app;
  // Linux has no helper (P7-linux: its supervisor only answers
  // helper_unavailable), so there the route is never selectable and a stored
  // peer preference is ignored. HTTPS is unaffected.
#if BUILDFLAG(IS_MAC)
  static constexpr bool kPeerRouteSupportedLocally = true;
#else
  static constexpr bool kPeerRouteSupportedLocally = false;
#endif

  struct Status {
    GURL origin;
    bool owner = false;
    bool enrolled = false;
    std::string workspace;
    std::string device_id;
    bool remote_browser_control_allowed = false;
    bool connected = false;
    bool iroh_selected = false;
    bool lan_advertised = false;
    bool https_advertised = false;
    // The engine advertises the peer route. Says nothing of local support.
    bool peer_advertised = false;
    // This browser can open it (kPeerRouteSupportedLocally). A caller offers
    // or selects the route only when both are true.
    bool peer_supported = kPeerRouteSupportedLocally;
    bool confirmation_pending = false;
    bool working = false;
    std::string_view message;
  };

  // Pure, unit-tested: the peer route is offered or selectable only when the
  // engine advertises it and this browser can open it.
  static bool PeerRouteSelectable(const Status& status) {
    return status.peer_advertised && status.peer_supported;
  }

  Status GetStatus() const;
  void RefreshRouteAdvertisement();
  // Arms a short-lived, explicit Join request for exactly one other Workspace.
  bool PrepareWorkspaceEnrollment(std::string workspace);
  bool HasPendingWorkspaceEnrollment() const;
  bool StageEnrollment(EnrollmentTicket ticket);
  void ConfirmEnrollment();
  void CancelEnrollment();
  void RetryCredentials();
  void SelectIrohTransport();
  void SelectHttpsTransport();
  void ReportIrohRouteUnavailable();
  std::optional<GURL> EffectiveEngineBaseUrl() const;
  // While the iroh route is selected, verified and live, and the device is
  // enrolled; nullopt otherwise.
  // Read-only proof for Welcome on the same native profile. No credential
  // or address is part of the result.
  bool HasLivePairedIrohRoute() const;
  std::optional<EdgeSyncPipeAccess> GetSyncPipeAccess() const;
  void RevokeEnrollment();
  GURL GetEnrollmentSettingsUrl() const;

 private:
  friend struct EdgeServiceTestPeer;

  struct PipeNetwork;

  struct Profile {
    std::string device_id;
    std::string workspace;
    std::string bearer;
    std::vector<std::pair<std::string, std::string>> outer_headers;
    std::string principal;
  };
  struct Call {
    Invocation invocation;
    std::unique_ptr<HostRequest> request;
    // browser.control calls (Gap 5) go to the browser's own lanes instead.
    std::unique_ptr<EdgeBrowserControl::CallHandle> browser;
  };

  static std::optional<Profile> ReadProfile(const GURL& origin,
                                            std::optional<std::string> encoded);
  using OwnershipLease = base::RefCountedData<base::ScopedFD>;
  void OnExplicitRead(uint64_t revision,
                      scoped_refptr<OwnershipLease> lease,
                      std::optional<std::string> encoded);
  void OnEnrollmentExchange(uint64_t revision,
                            std::string device_id,
                            std::optional<std::string> response);
  void OnEnrollmentStored(uint64_t revision,
                          scoped_refptr<OwnershipLease> lease,
                          std::string encoded,
                          bool stored);
  void OnRevocationBearer(uint64_t revision,
                          scoped_refptr<OwnershipLease> lease,
                          std::optional<std::string> bearer);
  void OnRevocationReply(uint64_t revision,
                         std::optional<std::string> response);
  void OnRevokedProfileRemoved(uint64_t revision,
                               scoped_refptr<OwnershipLease> lease,
                               bool removed);
  void StoreEnrollment(std::string encoded);
  EdgePairingKey PairingKey() const;
  std::optional<std::string> WorkspacePipeSelectionKey() const;
  void ClearRouteAdvertisement();
  void OnRouteAdvertisement(uint64_t revision,
                            std::optional<std::string> response);
  void NoteRouteAdvertisement(const std::string& response);
  void RestorePipeSelection();
  void OpenSelectedPipe();
  void OnHttpsReach(uint64_t revision, std::optional<std::string> response);
  void RefreshReachOverPipe(network::mojom::URLLoaderFactory* factory);
  void OnPipeReach(uint64_t revision,
                   uint64_t generation,
                   std::optional<std::string> response);
  bool ApplyReachRefresh(const std::string& response);
  void RetirePipeSelection();
  const iroh::VerifiedPipeLease* CurrentPipeLease() const;
  void OnIrohIdentity(uint64_t revision,
                      std::string peer_key,
                      std::string error);
  void OnIrohDiscovery(uint64_t revision,
                       std::string peer_key,
                       std::optional<std::string> response);
  void OnIrohBinding(uint64_t revision,
                     iroh::PipeTarget target,
                     std::optional<std::string> response);
  void FailIrohSetup();
  void StartSecondaryPipeSetup(std::string encoded);
  void OnSecondaryIdentity(uint64_t revision, std::string peer_key,
                           std::string error);
  void OnSecondaryDiscovery(uint64_t revision, std::string peer_key,
                            std::optional<std::string> response);
  void OnSecondaryBinding(uint64_t revision, iroh::PipeTarget target,
                          std::optional<std::string> response);
  void ClearSecondaryPipeSetup();
  void OnSecondarySelectionSaved(uint64_t revision);

  void AcquireOwnership();
  void OnOwnership(uint64_t revision, EdgeOwnershipAttempt attempt);
  void OnProfile(uint64_t revision, std::optional<std::string> encoded);
  void Connect();
  void Send(std::string message);
  void Disconnect();
  void OnClosed(uint64_t attempt);
  void ResetConnection();
  void UpdateCapabilities();
  void UpdateBrowserControlPolicy();
  // Gap 5 readiness: browser.control is in the manifest only while the
  // paired session is up, the private control endpoint has said hello (so
  // lanes can be granted and revoked), the automation host serves this
  // profile, and Gap 2's fence is compiled in. Adds or withdraws it, with a
  // fresh generation when it comes back, and publishes the change.
  void SyncBrowserControl();
  bool BrowserControlReady() const;
  std::vector<Capability> CapabilitiesForAdvertisement() const;
  void PublishCapabilities();
  void OnInvoke(Invocation invocation);
  void OnHostReply(std::string request_id,
                   std::optional<base::Value> payload,
                   std::string error_code);

  void OnConnected() override;
  void OnMessage(std::vector<uint8_t> message) override;
  void OnConnectionError(const std::string& message,
                         int net_error,
                         int response_code) override;
  void OnDropChannel(bool was_clean,
                     uint16_t code,
                     const std::string& reason,
                     std::optional<base::TimeDelta> elapsed) override;
  void OnError(const std::string& message) override;
  void OnClose() override;
  std::vector<network::mojom::HttpHeaderPtr> GetAdditionalHeaders() override;

  const raw_ref<EdgeCredentialReader> credentials_;
  const network::NetworkContextGetter context_;
  const scoped_refptr<network::SharedURLLoaderFactory> host_factory_;
  const raw_ptr<PrefService> prefs_;
  const raw_ptr<::Profile> browser_profile_;
  const PipeOpener pipe_opener_;
  // Gap 5. Null without a browser environment.
  std::unique_ptr<EdgeBrowserControl> browser_control_;
  std::optional<EdgeConfiguration> configuration_;
  std::optional<Profile> profile_;
  scoped_refptr<OwnershipLease> ownership_;
  std::optional<EnrollmentTicket> pending_enrollment_;
  struct WorkspaceEnrollmentIntent {
    std::string principal;
    std::string workspace;
    base::TimeTicks expires;
  };
  std::optional<WorkspaceEnrollmentIntent> workspace_enrollment_intent_;
  std::optional<Profile> secondary_setup_profile_;
  std::unique_ptr<iroh::PipeSupervisor> secondary_setup_supervisor_;
  std::unique_ptr<network::SimpleURLLoader> secondary_setup_request_;
  std::unique_ptr<network::SimpleURLLoader> enrollment_exchange_;
  std::unique_ptr<network::SimpleURLLoader> revocation_request_;
  std::unique_ptr<network::SimpleURLLoader> iroh_setup_request_;
  std::unique_ptr<network::SimpleURLLoader> https_reach_request_;
  std::unique_ptr<network::SimpleURLLoader> pipe_reach_request_;
  std::unique_ptr<network::SimpleURLLoader> route_advertisement_request_;
  std::optional<EdgeRouteAdvertisement> route_advertisement_;
  std::string route_server_id_;
  base::TimeTicks next_route_refresh_;
  base::TimeTicks route_advertisement_expiry_;
  std::optional<std::string> enrollment_to_save_;
  bool credential_operation_pending_ = false;
  std::string_view status_message_;

  std::vector<Capability> capabilities_;
  uint64_t capability_generation_ = 1;
  uint64_t settings_revision_ = 0;
  uint64_t attempt_ = 0;
  bool ownership_pending_ = false;
  bool closing_ = false;
  bool iroh_selected_ = false;
  bool iroh_pin_changed_ = false;
  bool pipe_open_pending_ = false;
  bool refresh_reach_over_pipe_ = false;
  std::optional<iroh::PipeTarget> iroh_target_;
  std::unique_ptr<PipeNetwork> pipe_network_;
  std::optional<Session> session_;
  std::unique_ptr<streaming_client::StreamingWebSocketClient> socket_;
  std::map<std::string, Call> calls_;
  base::OneShotTimer ownership_retry_;
  base::OneShotTimer reconnect_;
  base::OneShotTimer pipe_retry_;
  base::OneShotTimer handshake_timeout_;
  base::RepeatingTimer heartbeat_;
  base::TimeDelta backoff_ = base::Seconds(2);
  base::TimeDelta pipe_backoff_ = base::Seconds(2);
  base::WeakPtrFactory<EdgeService> secondary_setup_weak_factory_{this};
  base::WeakPtrFactory<EdgeService> weak_factory_{this};
};

// The band-3 owner calls this for the selected profile and destroys the
// service before that profile or the credential reader is shut down.
std::unique_ptr<EdgeService> CreateEdgeServiceForProfile(
    Profile& profile,
    EdgeCredentialReader& credentials);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_SERVICE_H_
