// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_SELECTED_ENGINE_H_
#define CHROME_BROWSER_MAGICAN_EDGE_SELECTED_ENGINE_H_

#include <stdint.h>

#include <optional>

#include "url/gurl.h"

namespace magican::edge {

// Blocking read of the same effective engine URL used by trusted Settings.
// Its own target so that callers outside Edge (tab purposes) need not depend
// on the Edge service, which depends on automation.
std::optional<GURL> ReadSelectedSettingsEngine();

struct SelectedEngineRoute {
  GURL url;
  uint64_t revision;
};

std::optional<SelectedEngineRoute> ReadSelectedSettingsEngineRoute();

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_SELECTED_ENGINE_H_
