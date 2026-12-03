// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_os_url_hook.h"

#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/no_destructor.h"

namespace magican::shell {

namespace {

// chrome::kMagicanScheme, spelled out so this leaf needs no more than base
// and url.
constexpr char kMagicanScheme[] = "magican";

OsUrlRouter& Router() {
  static OsUrlRouter router = nullptr;
  return router;
}

struct QueuedUrl {
  GURL url;
  base::WeakPtr<Profile> launch_profile;
  bool profile_allowed;
};

std::vector<QueuedUrl>& Queued() {
  static base::NoDestructor<std::vector<QueuedUrl>> queued;
  return *queued;
}

}  // namespace

bool OsUrlProfileAllowed(bool can_use_profile,
                         bool has_profile,
                         bool off_the_record) {
  return can_use_profile && has_profile && !off_the_record;
}

void QueueOsUrlsFromCommandLine(const base::CommandLine& command_line,
                                base::WeakPtr<Profile> launch_profile,
                                bool profile_allowed,
                                bool process_startup) {
  for (const auto& arg : command_line.GetArgs()) {
    // A launch argument is a file name or a URL; only a magican: URL is
    // ours.
    const GURL url(arg);
    if (!url.is_valid() || !url.SchemeIs(kMagicanScheme)) {
      continue;
    }
    if (process_startup || !Router()) {
      Queued().push_back({url, launch_profile, profile_allowed});
    } else {
      Router()(url, launch_profile, profile_allowed);
    }
  }
}

void SetOsUrlRouterAndFlush(OsUrlRouter router) {
  Router() = router;
  std::vector<QueuedUrl> queued = std::move(Queued());
  Queued().clear();
  if (!router) {
    return;
  }
  for (const QueuedUrl& entry : queued) {
    router(entry.url, entry.launch_profile, entry.profile_allowed);
  }
}

}  // namespace magican::shell
