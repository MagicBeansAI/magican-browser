// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_service.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/credential/credential_server.h"
#endif

namespace magican::credential {

namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
struct Service {
  std::unique_ptr<CredentialServer> server;
  base::CallbackListSubscription on_terminating;
};

std::unique_ptr<Service>& Slot() {
  static base::NoDestructor<std::unique_ptr<Service>> slot;
  return *slot;
}

void Stop() {
  Slot().reset();
}

#endif

}  // namespace

void MaybeStartCredentialBridge(AppsOwnerHandler apps_owner) {
#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_LINUX)
  return;
#else
  if (Slot()) {
    return;
  }
  // T5: the user's own browser owns the per-user credential socket.
  if (SkipDesktopSingletonWhenHeadless("credential")) {
    return;
  }
  const auto run = GetPrivateRunDirectory();
  if (!run.has_value() ||
      !OpenPrivateRunDirectory(*run, RunDirMode::kCreate).has_value()) {
    LOG(ERROR) << "magican credential: private run directory unavailable";
    return;
  }
  const auto socket_path = PrivateRunSocketPath(*run, "credential.sock");
  if (!socket_path.has_value()) {
    LOG(ERROR) << "magican credential: invalid private socket path";
    return;
  }
  // The platform's store, transport and permission words (on macOS the
  // login keychain, NSURLSession and TCC, exactly as before).
  std::unique_ptr<CredentialServer> server = CredentialServer::Start(
      *socket_path, CreateSessionSource(), CreateFetchTransport(),
      CreatePermissionStatusSource(), std::move(apps_owner));
  if (!server) {
    return;
  }
  auto service = std::make_unique<Service>();
  service->server = std::move(server);
  service->on_terminating =
      browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&Stop));
  Slot() = std::move(service);
#endif
}

}  // namespace magican::credential
