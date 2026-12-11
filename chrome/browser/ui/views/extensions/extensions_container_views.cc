// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/extensions/extensions_container_views.h"

bool ExtensionsContainerViews::CanToggleExtensionsMenuAt() const {
  return false;
}

void ExtensionsContainerViews::ToggleExtensionsMenuAt(
    views::BubbleAnchor anchor) {}
