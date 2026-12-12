// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/composer_page_viewport.h"

#include <utility>

namespace magican {

DEFINE_USER_DATA(ComposerPageViewport);

ComposerPageViewport::ComposerPageViewport(ui::UnownedUserDataHost& host,
                                           Measure measure)
    : measure_(std::move(measure)), registration_(host, *this) {}

ComposerPageViewport::~ComposerPageViewport() = default;

int ComposerPageViewport::BottomInset(content::WebContents& contents) const {
  return measure_.Run(contents);
}

}  // namespace magican
