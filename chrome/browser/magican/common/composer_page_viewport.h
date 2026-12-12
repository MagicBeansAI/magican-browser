// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_COMPOSER_PAGE_VIEWPORT_H_
#define CHROME_BROWSER_MAGICAN_COMMON_COMPOSER_PAGE_VIEWPORT_H_

#include "base/functional/callback.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"

namespace content {
class WebContents;
}

namespace magican {

// The Views owner measures its floating Composer over the exact page pane.
// Callers see only a bottom inset and have no ownership of the overlay.
class ComposerPageViewport {
 public:
  DECLARE_USER_DATA(ComposerPageViewport);

  using Measure = base::RepeatingCallback<int(content::WebContents&)>;
  ComposerPageViewport(ui::UnownedUserDataHost& host, Measure measure);
  ~ComposerPageViewport();

  int BottomInset(content::WebContents& contents) const;

 private:
  const Measure measure_;
  ui::ScopedUnownedUserData<ComposerPageViewport> registration_;
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_COMPOSER_PAGE_VIEWPORT_H_
