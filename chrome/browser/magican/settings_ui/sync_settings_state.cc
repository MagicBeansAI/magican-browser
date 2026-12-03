// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include <utility>

#include "base/no_destructor.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/browser_thread.h"

namespace magican::settings_ui {

bool CanCreateSyncBrowserProfile(const PrefService* local_state) {
  // Read on each checkpoint. Enterprise policy can change across an async
  // scan or a hub request. A profile created here has no Google sign-in.
  return local_state &&
         local_state->GetBoolean(prefs::kBrowserAddPersonEnabled) &&
         !local_state->GetBoolean(prefs::kForceBrowserSignin);
}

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
