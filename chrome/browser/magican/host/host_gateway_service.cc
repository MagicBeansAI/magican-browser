// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_gateway_service.h"

#include "base/callback_list.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/host/host_gateway_server.h"

namespace magican::host {

void MaybeStartHostGateway() {
  static base::NoDestructor<base::ScopedFD> wake;
  static base::NoDestructor<base::CallbackListSubscription> terminating;
  if (wake->is_valid()) {
    return;
  }
  // T5: the user's own browser owns the gateway socket and its token files.
  if (SkipDesktopSingletonWhenHeadless("host gateway")) {
    return;
  }
  *wake = StartHostGateway();
  if (wake->is_valid()) {
    *terminating = browser_shutdown::AddAppTerminatingCallback(
        base::BindOnce([] { wake->reset(); }));
  }
}

}  // namespace magican::host
