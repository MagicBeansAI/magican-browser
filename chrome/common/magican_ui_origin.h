// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_UI_ORIGIN_H_
#define CHROME_COMMON_MAGICAN_UI_ORIGIN_H_

#include "url/gurl.h"

namespace chrome {

// The Magican display alias and UI policy accept an explicit HTTP(S) origin
// on these two hostnames. Callers decide whether an absent override falls
// back to the display alias or to the selected engine.
inline bool IsValidMagicanUiOrigin(const GURL& origin) {
  return origin.is_valid() && origin.SchemeIsHTTPOrHTTPS() &&
         (origin.host() == "127.0.0.1" || origin.host() == "localhost") &&
         origin.EffectiveIntPort() > 0 && !origin.has_username() &&
         !origin.has_password() && origin.path() == "/" &&
         !origin.has_query() && !origin.has_ref();
}

}  // namespace chrome

#endif  // CHROME_COMMON_MAGICAN_UI_ORIGIN_H_
