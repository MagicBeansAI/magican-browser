// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_H_

#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/image_update.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

// The managed backend's image update: Tauri's perform_container_update and
// replace_container (updater.rs:111-266), R1 design section 4. One runtime
// mutation, which the service runs under its busy guard, the per-user lease
// and the owner marker (runtime_lifecycle_service.h), from a click.
//
// Tauri's one async function becomes blocking parts on the lifecycle
// sequence, each returning what comes next (ContainerUpdateStep), with the
// service's health waits (SetupHealthWait, UI thread) between them:
//
//   StartManagedContainerUpdate   a port no probe can check: refused, with
//                                nothing tagged. Else tag, pull, stage,
//                                re-read, stop, remove, pre-flight, run
//                             ->  kAwaitingHealth
//       | a failure after the tag   runs the recovery itself
//       v
//   health wait                   120 s
//       | failed
//       v
//   RecoverManagedContainerUpdate tag back, remove the new container,
//                                start or recreate the previous one
//       v
//   health wait                   ->  RecoveredContainerUpdateText
//
// Every step on the managed container reports KeyedContainerFailure's fixed
// text, since its environment holds the API keys (container_runtime.h).
namespace magican::runtime {

// wait_for_health's limit for the update (updater.rs:144-145). The wait is
// the service's, so it does not run here.
inline constexpr base::TimeDelta kImageUpdateHealthTimeout = base::Seconds(120);

// "magician:previous-<12 hex>" (updater.rs:188-189). Tauri hashed the
// container's name with BLAKE3; //crypto has no BLAKE3, and the tag never
// leaves this Mac, so the hash is SHA-256.
std::string ImageUpdateRollbackTag(std::string_view container_name);

// What replace_container knows between its blocking parts, and what the
// recovery and the service's health waits need after them (updater.rs:196-201).
struct ContainerUpdateState {
  // The configuration the update runs with, and the home its keys and its
  // data folder are read from. Set by the managed entry points for the
  // recovery's create and the health URL.
  RuntimeConfig config;
  base::FilePath home;
  // The tag the running image got before anything was pulled.
  std::string rollback_tag;
  // The previous container was running or restarting.
  bool was_active = false;
  // The failure being recovered from.
  std::string update_error;
  // The update reached the old container (updater.rs:213).
  bool touched = false;
  // The old container is gone (updater.rs:221), whatever happened to the
  // create after it.
  bool removed = false;
};

enum class ContainerUpdateStep {
  // The new container was created. Its health decides (updater.rs:223).
  kAwaitingHealth,
  // The update failed, the previous backend was started again or recreated,
  // and its health decides how the failure is worded (updater.rs:255-257).
  kAwaitingRecoveryHealth,
  // Nothing more runs: `answer` is perform_update's.
  kFinished,
};

struct ContainerUpdateProgress {
  ContainerUpdateStep step = ContainerUpdateStep::kFinished;
  // kFinished: Tauri's Ok(()), which the page receives as null, or its text.
  ContainerResult answer;
  // Set for the other two steps.
  ContainerUpdateState state;
};

// replace_container's first part (updater.rs:179-226) for the managed
// container whose record is `previous`: the running image is tagged, the
// configured image pulled, the create staged with the keys from
// magician.toml under `home`, the record read again, and then the old
// container stopped and removed, the ports checked and the new container
// created. The caller has admitted the update (ImageUpdateRefusalFor, and
// the LAN gates of container_runtime.h when network.expose_lan is on) and
// holds the lease. A port no probe can check is refused first, as the
// recreate's is, and nothing is touched. A failure from the tag on runs the
// recovery here and ends kFinished, or kAwaitingRecoveryHealth once the
// previous backend was started again.
// Blocking.
ContainerUpdateProgress StartManagedContainerUpdate(
    ContainerCli& cli,
    const base::FilePath& program,
    const RuntimeConfig& config,
    const base::FilePath& home,
    const ContainerRecord& previous);

// The recovery (updater.rs:230-266) after the new container's health wait
// failed with `health_error`. `replaced` is the kAwaitingHealth step's
// progress. The caller holds the lease. Blocking.
ContainerUpdateProgress RecoverManagedContainerUpdate(
    ContainerUpdateProgress replaced,
    std::string health_error);

// The answer once the restored backend's health wait answered: Tauri's
// first sentence for a failure whose recovery held, or its third for one
// whose recovery failed too (updater.rs:262-264).
std::string RecoveredContainerUpdateText(
    const ContainerUpdateState& state,
    const base::expected<bool, std::string>& health);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_H_
