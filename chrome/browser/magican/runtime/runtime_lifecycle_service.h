// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/app_update.h"
#include "chrome/browser/magican/runtime/connect_route.h"
#include "chrome/browser/magican/runtime/container_update.h"
#include "chrome/browser/magican/runtime/desktop_config.h"
#include "chrome/browser/magican/runtime/env_file.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "chrome/browser/magican/runtime/lifecycle_commands.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/read_coalescer.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_health_wait.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "chrome/browser/magican/runtime/setup_runner.h"
#include "url/gurl.h"

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace magican::runtime {

class ConnectRouteOperation;
class RegistryDigestFetch;
struct AppUpdateCheckState;
struct UninstallRequest;

// The browser's port of Tauri's get_status, start/stop/restart_container
// (native and container placements), check_ports, free_ports, the restart
// half of activate_onboarding, check_for_updates' digest check, uninstall
// with its data-folder review (get_uninstall_data_paths), and the local env
// editor's snapshot and save, setup's recreate_loopback (C1, 2 Dec 20:50)
// and perform_update's image update (container_update.h), mutations through
// Run, RunUpdate and the others. UI thread.
//
// Commands that change state run on one sequence, one at a time: another
// answers kBusyText. Each also holds the per-user runtime-lifecycle lease
// (lifecycle_owner.h) for its whole run, so a command in another browser
// process of the same user answers kBusyText too (X1 r1 I3). get_status,
// check_ports, check_for_updates, get_environment_snapshot and
// get_uninstall_data_paths only read, and run as their own pool tasks, so a
// slow launchctl or container CLI never holds them up. Every child process
// runs under a watchdog (tool_runner.h).
//
// At most one get_status, one check_ports, one check_for_updates, one
// get_environment_snapshot and one get_uninstall_data_paths are in flight,
// for every page together: a request that comes while one runs gets that
// one's answer (self r1 m4), so no page can start lsof, ps, a container CLI,
// a registry fetch, a .env read or an uninstall review without bound. A
// get_status or check_for_updates that joins another uses the first
// caller's URL loader factory.
class RuntimeLifecycleService {
 public:
  // A Tauri command's Ok value (null for Ok(())) or its error string.
  using Result = base::expected<base::Value, std::string>;

  // What a command answers, and what the page learns about ports.
  struct Reply {
    Reply();
    explicit Reply(Result result);
    Reply(Reply&&);
    Reply& operator=(Reply&&);
    ~Reply();

    // A copy, for a read answered to more than one caller.
    Reply Clone() const;

    Result result;
    // A port check the page has now seen: check_ports' answer, or a
    // start's pre-check that Tauri emits as `port-conflict`. Its pids, kept
    // here and never sent to the page (PortCheckToValue), are the only ones
    // a later free_ports from the page may signal, by port (D6 = B).
    std::optional<PortConflicts> port_check;
    // Tell the page `port-conflict` with `port_check`, as Tauri's
    // app.emit("port-conflict") (commands.rs:1778,1792).
    bool emit_port_conflict = false;
  };
  using ReplyCallback = base::OnceCallback<void(Reply)>;

  static RuntimeLifecycleService& GetInstance();
  // Read or retry the installed supervisor's private, PID-checked feed state.
  // Empty JSON / false means unknown or refused, never a synthetic success.
  void ReadFeedRecovery(base::OnceCallback<void(std::string)> callback);
  void RetryFeedRecovery(std::string generation,
                         base::OnceCallback<void(bool)> callback);

  RuntimeLifecycleService(const RuntimeLifecycleService&) = delete;
  RuntimeLifecycleService& operator=(const RuntimeLifecycleService&) = delete;

  // The caller has already applied DecideInvoke. `url_loader_factory` runs
  // get_status's health checks. `to_free` is free_ports' list, already cut
  // down to the page's last port check. A state-changing command also needs
  // the runtime-lifecycle owner marker to name the browser, and the per-user
  // lease, which it holds until it answers.
  void Run(LifecycleCommand command,
           scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
           PortConflicts to_free,
           ReplyCallback callback);

  // Native menu-bar status includes local control availability.
  void ReadTrayStatus(scoped_refptr<network::SharedURLLoaderFactory> factory,
                      ReplyCallback callback);

  enum class BackendServiceAction { kRestart, kStop };

  // Native tray only. Uses the same owner and mutation lease as Run().
  void RunBackendService(BackendServiceAction action, ReplyCallback callback);

  // The setup commands (P2-02 slice 3): get_setup_options,
  // apply_setup_selection and approve_setup. `args` has passed DecideInvoke.
  // `emit` tells the invoking page setup-progress and setup-consent-needed,
  // on the UI thread; Tauri broadcasts them to every window. get_setup_options
  // only reads, coalesced like get_status. The other two change state: they
  // take the busy guard and the lease for their whole run, health waits
  // included, and need the owner marker. `url_loader_factory` runs the
  // health waits.
  void RunSetup(
      LifecycleCommand command,
      const base::Value* args,
      scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
      SetupEmitter emit,
      ReplyCallback callback);

  // restart_with_new_config (P2-02 slice 4). `config` has passed
  // DecideInvoke. It changes state: the busy guard, the lease and the owner
  // marker, as every mutation. It validates, saves magician.toml under
  // ConfigFileLock, marks onboarding incomplete when the engine changed,
  // then restarts the native backend or recreates the managed container
  // (slice 4b), whose `port-conflict` it reports as start_container does.
  void RunRestartWithNewConfig(DesktopConfig config, ReplyCallback callback);

  // uninstall (commands.rs:1545-1553, P2-02 slice 5). `request` has passed
  // DecideInvoke, click included. It changes state: the busy guard, the
  // lease and the owner marker, as every mutation. It runs run_cleanup
  // (uninstall_runner.h) on the lifecycle sequence, which checks the DELETE
  // confirmation and the reviewed data folders before its first step, and
  // answers its summary.
  void Uninstall(UninstallRequest request, ReplyCallback callback);

  // get_uninstall_data_paths (commands.rs:1545-1547): the data folders a
  // data-removing uninstall would delete now (uninstall_runner.h), for This
  // Mac to show before the user types DELETE. It only reads: no click, owner
  // marker or lease, and coalesced like get_environment_snapshot.
  void GetUninstallDataPaths(ReplyCallback callback);

  // get_environment_snapshot (env_file.rs:57-61, P2-02 slice 6). It only
  // reads: no click, owner marker or lease, and coalesced like get_status.
  // The snapshot's previews mask the values of secret keys.
  void GetEnvironmentSnapshot(ReplyCallback callback);

  // save_environment_value (env_file.rs:77-86). `edit` has passed
  // DecideInvoke, click included. It changes state: the busy guard, the
  // lease and the owner marker, as every mutation. It writes the runtime
  // .env on the lifecycle sequence and answers the new snapshot.
  void SaveEnvironmentValue(EnvValueEdit edit, ReplyCallback callback);

  // perform_update (commands.rs:1530-1537), the image update of R1 design
  // section 4. `type` has passed DecideInvoke, click included. `container`
  // and `all` change state: the busy guard, the lease and the owner marker,
  // as every mutation, held through two health waits at most. `app` and
  // `all` carry the release the page showed; `all` runs that app half only
  // after a successful image replacement.
  void RunUpdate(UpdateType type,
                 scoped_refptr<network::SharedURLLoaderFactory> factory,
                 std::optional<AppUpdateOfferMatch> app_offer,
                 ReplyCallback callback);

  // perform_app_update. `offer` is the release the page showed. A fresh
  // signed feed must still name it, or nothing is downloaded. A staged
  // release restarts only when `offer` is that release.
  void ApplyOfferedAppUpdate(
      AppUpdateOfferMatch offer,
      scoped_refptr<network::SharedURLLoaderFactory> factory,
      ReplyCallback callback);

  // The scheduler enters the same mutation path with the checked image and
  // an explicit source. Scheduled admission never reads the LAN owner.
  void RunOfferedContainerUpdate(ContainerUpdateOffer offer,
                                 ContainerUpdateSource source,
                                 base::OnceCallback<void(bool)> callback);

  // This Mac's local remote-device Settings. The read coalesces like status.
  // A switch runs with the runtime owner and lease through tunnel verification
  // and saving the local environment selection.
  void GetConnectRouteStatus(
      scoped_refptr<network::SharedURLLoaderFactory> factory,
      ReplyCallback callback);
  void SetConnectRoute(
      ConnectRouteSelection selection,
      scoped_refptr<network::SharedURLLoaderFactory> factory,
      ReplyCallback callback);

 private:
  friend class base::NoDestructor<RuntimeLifecycleService>;
  using Factory = scoped_refptr<network::SharedURLLoaderFactory>;
  using HealthResult = base::expected<bool, std::string>;
  // What the lifecycle sequence found: the admission, and the lease's fd
  // when it is kRun.
  using LeaseResult = std::pair<MutationAdmission, base::ScopedFD>;
  // A mutation's work once it holds busy_ and the lease.
  using LeasedWork = base::OnceCallback<void(ReplyCallback)>;

  RuntimeLifecycleService();
  ~RuntimeLifecycleService();

  // Every mutation (X1 r1 I3): with busy_ already set, takes the per-user
  // lease on the lifecycle sequence, then runs `work` on this thread while
  // both are held. A refused lease answers `callback` and ends the mutation.
  // Setup's install and uninstall start here too.
  void RunMutation(ReplyCallback callback, LeasedWork work);
  void OnLeaseTaken(ReplyCallback callback, LeasedWork work, LeaseResult lease);
  // Clears busy_ and releases the lease, on the lifecycle sequence after the
  // mutation's last task and before the next mutation's lease.
  void EndMutation();
  void RunBackendServiceLeased(BackendServiceAction action,
                               ReplyCallback callback);
  void RunCommandLeased(LifecycleCommand command,
                        PortConflicts to_free,
                        ReplyCallback callback);
  void RunRestartWithNewConfigLeased(DesktopConfig config,
                                     ReplyCallback callback);
  void UninstallLeased(UninstallRequest request, ReplyCallback callback);
  void SaveEnvironmentValueLeased(EnvValueEdit edit, ReplyCallback callback);
  void RunContainerUpdate(UpdateType type,
                          Factory factory,
                          std::optional<ContainerUpdateOffer> offer,
                          ContainerUpdateSource source,
                          std::optional<AppUpdateOfferMatch> app_offer,
                          ReplyCallback callback);
  void RunUpdateLeased(UpdateType type,
                       Factory factory,
                       std::optional<ContainerUpdateOffer> offer,
                       ContainerUpdateSource source,
                       std::optional<AppUpdateOfferMatch> app_offer,
                       ReplyCallback callback);
  void OnContainerUpdateDone(UpdateType type,
                             Factory factory,
                             std::optional<AppUpdateOfferMatch> app_offer,
                             ReplyCallback callback,
                             ContainerResult result);
  void SetConnectRouteLeased(ConnectRouteSelection selection,
                             Factory factory,
                             ReplyCallback callback);
  void RunSetupLeased(std::optional<SetupSelection> selection,
                      std::optional<ApproveSetupArgs> approval,
                      Factory url_loader_factory,
                      SetupEmitter emit,
                      ReplyCallback callback);

  // Answers and ends the mutation.
  void OnCommandDone(ReplyCallback callback, Reply reply);
  void OnStatusRead(Reply reply);
  void OnPortCheckRead(Reply reply);
  void OnEnvironmentRead(Reply reply);
  void OnUninstallPathsRead(Reply reply);
  void OnConnectRouteRead(base::expected<base::DictValue, std::string> result);
  void OnConnectRouteWritten(ReplyCallback callback,
                             base::expected<base::DictValue, std::string> result);
  // check_for_updates (commands.rs:1502,1930-1942): the remote digest comes
  // from the registry here, for Docker and Apple Container alike (self r1
  // I2). `local` holds every local digest of the image (self r2 m1).
  // `refused`: the image update's one rule refused (image_update.h), so the
  // check answers no container_update without asking the registry, as
  // Tauri's check did for a container that is missing, a pinned image or
  // another image (updater.rs:87-92).
  void OnUpdateFacts(Factory factory,
                     bool has_runtime,
                     bool refused,
                     std::string image,
                     std::vector<std::string> local);
  // Answers every check_for_updates caller waiting.
  void OnRemoteDigest(Factory factory,
                      std::string image,
                      std::vector<std::string> local,
                      std::string remote_digest);
  void OnAppUpdateChecked(std::string image,
                          std::string local_digest,
                          std::string remote_digest,
                          AppUpdateCheckState app);

  void OnSetupOptionsRead(base::Value options);
  void OnApplyStarted(Factory factory,
                      SetupEmitter emit,
                      ReplyCallback callback,
                      ApplyStart start);
  void OnConnectHealth(SetupEmitter emit,
                       ReplyCallback callback,
                       SetupPlacement placement,
                       RuntimeConfig config,
                       HealthResult health);
  void OnApproveStarted(Factory factory,
                        SetupEmitter emit,
                        ReplyCallback callback,
                        ApproveStart start);
  void OnNativeEngineHealth(Factory factory,
                            SetupEmitter emit,
                            ReplyCallback callback,
                            NativeInstall install,
                            HealthResult health);
  void OnNativeMagicutorHealth(SetupEmitter emit,
                               ReplyCallback callback,
                               NativeInstall install,
                               HealthResult health);
  // execute_setup's engine health wait for the managed container
  // (setup.rs:1191-1208), then FinishContainerSetup (P2-02 slice 4b).
  void OnContainerHealth(SetupEmitter emit,
                         ReplyCallback callback,
                         ContainerInstall install,
                         HealthResult health);
  void OnSetupStepDone(ReplyCallback callback, SetupResult result);

  // One health wait at a time, owned here; `done` runs on the UI thread.
  void WaitForHealth(Factory factory,
                     const GURL& url,
                     base::TimeDelta timeout,
                     SetupHealthWait::Mode mode,
                     SetupHealthWait::Done done);
  // Drops the finished wait later: it is still on the stack.
  void ReleaseHealthWait();
  // Runs `step` on the lifecycle sequence, then answers and ends the
  // mutation.
  void PostSetupStep(base::OnceCallback<SetupResult()> step,
                     ReplyCallback callback);

  SEQUENCE_CHECKER(sequence_checker_);
  const scoped_refptr<base::SequencedTaskRunner> task_runner_;
  bool busy_ = false;
  bool feed_status_busy_ = false;
  bool feed_retry_busy_ = false;
  // The runtime-lifecycle lease, held while a mutation runs.
  base::ScopedFD lease_;
  ReadCoalescer<Reply> status_reads_;
  ReadCoalescer<Reply> port_check_reads_;
  ReadCoalescer<Reply> setup_option_reads_;
  ReadCoalescer<Reply> update_reads_;
  ReadCoalescer<Reply> environment_reads_;
  ReadCoalescer<Reply> uninstall_path_reads_;
  ReadCoalescer<Reply> connect_route_reads_;
  std::unique_ptr<ConnectRouteOperation> connect_route_read_;
  std::unique_ptr<ConnectRouteOperation> connect_route_write_;
  // The registry digest, while a check_for_updates runs.
  std::unique_ptr<RegistryDigestFetch> registry_fetch_;
  std::unique_ptr<SetupHealthWait> health_wait_;
  // What the last consent step found installed, for approve_setup's
  // manifest, as Tauri keeps it in AppState (setup.rs:373-377,734-740).
  std::optional<PreExistingState> pre_existing_;
  base::WeakPtrFactory<RuntimeLifecycleService> weak_factory_{this};
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_RUNTIME_LIFECYCLE_SERVICE_H_
