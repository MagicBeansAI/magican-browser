// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include <utility>

#include "base/no_destructor.h"
#include "content/public/browser/browser_thread.h"

namespace magican::settings_ui {

// static
scoped_refptr<SyncIdHold> SyncIdHold::TryAcquire(const std::string& id) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!Reserved().insert(id).second) {
    return nullptr;
  }
  return base::WrapRefCounted(new SyncIdHold(id));
}

SyncIdHold::SyncIdHold(std::string id) : id_(std::move(id)) {}

SyncIdHold::~SyncIdHold() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  Reserved().erase(id_);
}

// static
std::set<std::string>& SyncIdHold::Reserved() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  static base::NoDestructor<std::set<std::string>> ids;
  return *ids;
}

}  // namespace magican::settings_ui
