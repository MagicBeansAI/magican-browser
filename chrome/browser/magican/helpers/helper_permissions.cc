// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/helper_permissions.h"

#include "base/no_destructor.h"
#include "base/synchronization/lock.h"

namespace magican::helpers {
namespace {

struct PermissionSnapshot {
  base::Lock lock;
  base::DictValue values GUARDED_BY(lock);
};

PermissionSnapshot& Snapshot() {
  static base::NoDestructor<PermissionSnapshot> snapshot;
  return *snapshot;
}

}  // namespace

base::DictValue ReadHelperPermissions() {
  auto& snapshot = Snapshot();
  base::AutoLock lock(snapshot.lock);
  return snapshot.values.Clone();
}

void UpdateHelperPermissions(const base::DictValue& status) {
  auto& snapshot = Snapshot();
  base::AutoLock lock(snapshot.lock);
  for (const char* key : {"microphone", "speech_recognition", "accessibility",
                          "screen_recording"}) {
    const auto* word = status.FindString(key);
    if (word &&
        (*word == "granted" || *word == "missing" || *word == "unknown")) {
      snapshot.values.Set(key, *word);
    }
  }
}

void ClearHelperPermissions() {
  auto& snapshot = Snapshot();
  base::AutoLock lock(snapshot.lock);
  snapshot.values.clear();
}

}  // namespace magican::helpers
