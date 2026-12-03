// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/session_linux.h"

#include <memory>

#include "base/environment.h"

namespace magican::os {

DisplaySession DisplaySessionFor(base::nix::SessionType type) {
  switch (type) {
    case base::nix::SessionType::kX11:
      return DisplaySession::kX11;
    case base::nix::SessionType::kWayland:
      return DisplaySession::kWayland;
    case base::nix::SessionType::kUnset:
    case base::nix::SessionType::kOther:
    case base::nix::SessionType::kUnspecified:
    case base::nix::SessionType::kTty:
    case base::nix::SessionType::kMir:
      return DisplaySession::kOther;
  }
  return DisplaySession::kOther;
}

DisplaySession CurrentDisplaySession() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  return DisplaySessionFor(base::nix::GetSessionType(*env));
}

bool InAppSandbox() {
  return base::nix::GetAppSandbox() != base::nix::AppSandbox::kNone;
}

}  // namespace magican::os
