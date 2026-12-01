// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menus_bridge.h"

#include "base/no_destructor.h"
#include "content/public/browser/browser_thread.h"

namespace magican::menus {

namespace {

base::FilePath& RunDirectorySlot() {
  static base::NoDestructor<base::FilePath> slot;
  return *slot;
}

}  // namespace

void SetRunDirectory(const base::FilePath& run_directory) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  RunDirectorySlot() = run_directory;
}

base::FilePath GetRunDirectory() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return RunDirectorySlot();
}

}  // namespace magican::menus
