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

std::vector<GURL>& Queued() {
  static base::NoDestructor<std::vector<GURL>> queued;
  return *queued;
}

}  // namespace

void QueueOsUrlsFromCommandLine(const base::CommandLine& command_line,
                                Profile* profile,
                                bool process_startup) {
  for (const auto& arg : command_line.GetArgs()) {
    // A launch argument is a file name or a URL; only a magican: URL is
    // ours.
    const GURL url(arg);
    if (!url.is_valid() || !url.SchemeIs(kMagicanScheme)) {
      continue;
    }
    if (process_startup || !Router()) {
      Queued().push_back(url);
    } else {
      Router()(url, profile);
    }
  }
}

void SetOsUrlRouterAndFlush(OsUrlRouter router) {
  Router() = router;
  std::vector<GURL> queued = std::move(Queued());
  Queued().clear();
  if (!router) {
    return;
  }
  for (const GURL& url : queued) {
    router(url, /*profile=*/nullptr);
  }
}

}  // namespace magican::shell
