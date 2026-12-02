// Copyright 2014 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/sessions/session_service_utils.h"

#include "build/build_config.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/web_contents.h"

sessions::SessionWindow::WindowType WindowTypeForBrowserType(
    BrowserWindowInterface::Type type) {
  switch (type) {
    case BrowserWindowInterface::TYPE_NORMAL:
      return sessions::SessionWindow::TYPE_NORMAL;
    case BrowserWindowInterface::TYPE_POPUP:
      return sessions::SessionWindow::TYPE_POPUP;
    case BrowserWindowInterface::TYPE_FLOATING:
      // For now, floating windows can be treated like popups.
      return sessions::SessionWindow::TYPE_POPUP;
    case BrowserWindowInterface::TYPE_APP:
      return sessions::SessionWindow::TYPE_APP;
    case BrowserWindowInterface::TYPE_DEVTOOLS:
      return sessions::SessionWindow::TYPE_DEVTOOLS;
    case BrowserWindowInterface::TYPE_APP_POPUP:
      return sessions::SessionWindow::TYPE_APP_POPUP;
  }
  NOTREACHED();
}

BrowserWindowInterface::Type BrowserTypeForWindowType(
    sessions::SessionWindow::WindowType type) {
  switch (type) {
    case sessions::SessionWindow::TYPE_NORMAL:
      return BrowserWindowInterface::TYPE_NORMAL;
    case sessions::SessionWindow::TYPE_POPUP:
      return BrowserWindowInterface::TYPE_POPUP;
    case sessions::SessionWindow::TYPE_APP:
      return BrowserWindowInterface::TYPE_APP;
    case sessions::SessionWindow::TYPE_DEVTOOLS:
      return BrowserWindowInterface::TYPE_DEVTOOLS;
    case sessions::SessionWindow::TYPE_APP_POPUP:
      return BrowserWindowInterface::TYPE_APP_POPUP;
  }
  NOTREACHED();
}

bool IsMagicanLanePartitionContents(content::WebContents* contents) {
  if (!contents) {
    return false;
  }
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  content::StoragePartition* partition =
      frame ? frame->GetStoragePartition() : nullptr;
  // tabless_policy.h kPartitionDomain. Spelled out here: sessions does not
  // depend on Magican's automation target.
  return partition &&
         partition->GetConfig().partition_domain() == "magicanlane";
}
