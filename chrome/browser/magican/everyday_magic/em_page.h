// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PAGE_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PAGE_H_

#include "chrome/browser/magican/everyday_magic/em_denylist.h"
#include "url/gurl.h"

class GURL;

namespace net {
class HttpResponseHeaders;
}

namespace magican::em {

// Facts the browser knows before it asks the renderer for any text.
struct PageFacts {
  bool off_the_record = false;
  bool guest = false;
  bool automation = false;
  bool no_ai = false;
  bool prerender = false;
  bool primary = false;
  bool error_page = false;
  bool devtools = false;
  bool opaque_origin = false;
  // True only for a commit whose proxy chain is direct and whose socket
  // peer is public. A proxy peer, a missing chain, or a reused frame host
  // leaves this false.
  bool network_public = false;
  GURL url;
};

enum class Exclusion {
  kNone,
  kIncognito,
  kGuest,
  kAutomation,
  kNoAi,
  kPrerender,
  kSubframe,
  kError,
  kDevTools,
  kOpaque,
  kScheme,
  kPrivateHost,
  kSensitive,
  kUnusableUrl,
};

// Browser exclusions, in the order the ingress contract lists them.
// Visibility is not an exclusion: a hidden tab pauses, it does not revoke.
Exclusion ExcludePage(const PageFacts& facts,
                      const Denylist& denylist,
                      bool allow_correspondence_selection = false);

// Response-level corroboration for the small set of supported public article
// routes. The caller must also prove an anonymous direct committed navigation.
bool IsPublicStaticArticleResponse(const GURL& url,
                                   const net::HttpResponseHeaders& headers);

// An independent browser commit proof is required even for a public track.
bool IsPublicCaptionDocumentResponse(const GURL& url,
                                     const net::HttpResponseHeaders& headers,
                                     bool anonymous_direct_commit);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_PAGE_H_
