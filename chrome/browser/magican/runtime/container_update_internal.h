// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_INTERNAL_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_INTERNAL_H_

#include <string>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_api_keys.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_update.h"

// The image update's blocking parts with their seams: the create host, the
// port ops and the reader of magician.toml's [api_keys], as
// RecreateContainerReadingKeys takes them (container_create_internal.h). A
// private header of :core, as that one is: the reader names ContainerApiKeys,
// so :runtime cannot include it, and the service reaches the update through
// container_update.h. The managed entry points are in container_create.cc,
// next to the reader itself; the unit tests drive these with fakes.
namespace magican::runtime {

using ContainerUpdateKeysReader =
    base::FunctionRef<base::expected<ContainerApiKeys, std::string>()>;

// RunManagedContainerUpdate (container_update.h), whose admission is the
// caller's as well. Blocking.
ContainerUpdateProgress StartContainerUpdate(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    const ContainerCreateConfig& create,
    const ContainerRecord& previous,
    ContainerUpdateKeysReader read_keys,
    std::string_view expected_digest = {});

// Recover using the original tool, configuration and API-key reader.
ContainerUpdateProgress RecoverContainerUpdate(
    ContainerCli& cli,
    ContainerCreateHost& host,
    const ContainerCreateConfig& create,
    ContainerUpdateState replaced,
    std::string health_error,
    ContainerUpdateKeysReader read_keys);

// Wait for the specific replacement, then perform and verify any recovery.
ContainerResult SettleContainerUpdate(ContainerCli& cli,
                                      ContainerCreateHost& host,
                                      const RuntimeConfig& config,
                                      const ContainerCreateConfig& create,
                                      ContainerUpdateProgress progress,
                                      ContainerUpdateKeysReader read_keys);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_UPDATE_INTERNAL_H_
