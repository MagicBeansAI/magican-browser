// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_

#include <memory>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_api_keys.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

// The halves of the managed container's create that take the API keys
// themselves (self r1 I3). A private header of :core: BUILD.gn's `public`
// list for :core leaves it out, and only :unit_tests is a friend, so
// :runtime (the service, the WebUI handler, the host relay) cannot include
// it. :core's own callers reach these through container_create.h, whose
// managed create and recreate read the keys in container_create.cc.
namespace magican::runtime {

// rt.start up to `run`, changing no container: the leftover env-files swept
// (the caller holds the lease), the keys checked for the env-file, Apple
// Container's system and DNS, the data folder and seed, the keyring, then
// the env-file written, checked and synced when a key is set. The first
// failure stops it, and nothing it wrote is left (X1 r2 I2).
base::expected<std::unique_ptr<ContainerCreateStage>, std::string>
StageContainerCreate(ContainerCli& cli,
                     ContainerCreateHost& host,
                     const ContainerCreateConfig& config,
                     const ContainerApiKeys& keys);

// rt.start: StageContainerCreate, then the stage's `run`. The env-file is
// removed right after `run`, whether it succeeded, failed or timed out. A
// failed `run` is KeyedContainerFailure's fixed text: nothing the CLI
// printed is passed on (X1 r2 I1).
ContainerResult CreateContainer(ContainerCli& cli,
                                ContainerCreateHost& host,
                                const ContainerCreateConfig& config,
                                const ContainerApiKeys& keys);

// recreate_container_inner after the runtime check. First
// `ports.FirstUnknown`: a port the probe cannot check is refused with
// CantCheckPortError before anything is staged or changed (C1, 3 Dec
// 00:05). Then StageContainerCreate, env-file included, before anything
// changes (X1 r2 I2); then the inspect,
// RemoveContainerForReplace (stop if running or restarting, remove if
// present), 500 ms, the port pre-flight, then the stage's `run`. Tauri
// frees every port holder after the stop, the app's or not (:1897-1916); this
// uses PreflightPorts (the in-process probe first), which frees no holder
// and reports one as PortInUseError, with the ports offered for
// `port-conflict` (D6). Its already_running (the managed container running
// again after the removal, its own record publishing the configured
// ports) answers success without `run`.
// The part after the removal is RunStagedCreateAfterRemoval
// (container_create.h), which the image update runs after a re-reading of
// the container's record instead (container_update.h).
ContainerStartResult RecreateContainer(ContainerCli& cli,
                                       ContainerCreateHost& host,
                                       PortOps& ports,
                                       const RuntimeConfig& config,
                                       const ContainerCreateConfig& create,
                                       const ContainerApiKeys& keys);

// RecreateContainer with the keys from `read_keys`, which runs only once
// `ports.FirstUnknown` found every port checkable (X3 x3fix-eacces r1 m1):
// a port the probe cannot check is refused with CantCheckPortError before
// magician.toml's [api_keys] is read. A failed read is refused with its
// text, before anything is staged or changed. RecreateContainer then checks
// the ports again before its stage.
ContainerStartResult RecreateContainerReadingKeys(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    const ContainerCreateConfig& create,
    base::FunctionRef<base::expected<ContainerApiKeys, std::string>()>
        read_keys);

// The runs ScheduleContainerEnvSweep's chain for `support_dir` has made in
// this process. For tests. Any thread.
int ContainerEnvSweepRunsForTesting(const base::FilePath& support_dir);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_
