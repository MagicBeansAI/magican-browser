// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_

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

// rt.start: Apple Container's system and DNS first, then the data folder
// and seed, the keyring, the env-file when a key is set, and `run`. The
// env-file is removed right after `run`, whether it succeeded, failed or
// timed out. A failed `run` is KeyedContainerFailure's fixed text: nothing
// the CLI printed is passed on (X1 r2 I1).
ContainerResult CreateContainer(ContainerCli& cli,
                                ContainerCreateHost& host,
                                const ContainerCreateConfig& config,
                                const ContainerApiKeys& keys);

// recreate_container_inner after the runtime check: the keys checked for the
// env-file, then the keyring, before anything changes; then
// RemoveContainerForReplace (stop if running or restarting, remove if
// present), 500 ms, the port pre-flight, then CreateContainer. Tauri
// frees every port holder after the stop, the app's or not (:1897-1916); this
// uses PreflightContainerPorts, which frees only the app's own and reports a
// foreign holder with the port check for `port-conflict` (D6).
ContainerStartResult RecreateContainer(ContainerCli& cli,
                                       ContainerCreateHost& host,
                                       PortOps& ports,
                                       const RuntimeConfig& config,
                                       const ContainerCreateConfig& create,
                                       const ContainerApiKeys& keys);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_CREATE_INTERNAL_H_
