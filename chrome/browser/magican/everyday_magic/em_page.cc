// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_page.h"

#include "chrome/browser/magican/everyday_magic/em_url.h"

namespace magican::em {

Exclusion ExcludePage(const PageFacts& facts,
                      const Denylist& denylist,
                      bool allow_correspondence_selection) {
  if (facts.off_the_record) {
    return Exclusion::kIncognito;
  }
  if (facts.guest) {
    return Exclusion::kGuest;
  }
  if (facts.automation) {
    return Exclusion::kAutomation;
  }
  if (facts.no_ai) {
    return Exclusion::kNoAi;
  }
  if (facts.prerender) {
    return Exclusion::kPrerender;
  }
  if (!facts.primary) {
    return Exclusion::kSubframe;
  }
  if (facts.error_page) {
    return Exclusion::kError;
  }
  if (facts.devtools ||
      (facts.url.is_valid() && facts.url.SchemeIs("devtools"))) {
    return Exclusion::kDevTools;
  }
  if (facts.opaque_origin) {
    return Exclusion::kOpaque;
  }
  if (!facts.url.is_valid() || !facts.url.SchemeIsHTTPOrHTTPS() ||
      facts.url.has_username() || facts.url.has_password() ||
      facts.url.host().empty()) {
    return Exclusion::kScheme;
  }
  if (!facts.network_public || IsPrivateOrInternalHost(facts.url)) {
    return Exclusion::kPrivateHost;
  }
  if (denylist.Matches(facts.url) &&
      !(allow_correspondence_selection && denylist.CorrespondenceFor(facts.url))) {
    return Exclusion::kSensitive;
  }
  if (!SanitizePageUrl(facts.url)) {
    return Exclusion::kUnusableUrl;
  }
  return Exclusion::kNone;
}

}  // namespace magican::em
