// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_URL_H_
#define CHROME_BROWSER_MAGICAN_URL_H_

#include <string>
#include <string_view>

#include "url/gurl.h"

namespace chrome {

// Magican: Desktop actions are reserved outside the web UI.
bool IsMagicanDesktopLink(const GURL& url);

// The document path for an ordinary magican:// alias. Query and fragment
// remain on the source URL. Invalid aliases and desktop actions have no path.
std::string MagicanAppPathForAlias(const GURL& url);

// Resolves a public app alias against the configured UI origin.
GURL MagicanAppDestinationForAlias(const GURL& url, const GURL& origin);

// Redirects a retired Thread address on the packaged or configured local UI.
// Returns an invalid URL when no rewrite applies.
GURL RetiredThreadDestination(const GURL &url, const GURL &ui_origin);

// Returns the public URL of an app document or old alias. Other URLs are
// returned verbatim. This is for display and browser-initiated app openers.
GURL PublicMagicanAppUrl(const GURL& url);

// Matches both old packaged documents and public Feed aliases.
bool IsMagicanFeedTabUrl(const GURL& url);
bool IsPlainMagicanFeedTabUrl(const GURL& url);

// A Loom Conversations row the engine lists for a kept Drop has the id
// "drop:" plus the Drop id; it is not a chat session id. Returns the Drop id,
// or an empty string when `conversation_id` is not that form (or names no Drop).
std::string KeptDropIdFromConversationId(std::string_view conversation_id);

// The Feed's own deep link for a Drop, the same route the web "Back to the
// Drop" link uses (/home?view=drops&feed_item=<Drop id>), as the public alias.
GURL MagicanFeedDropUrl(std::string_view drop_id);

}  // namespace chrome

#endif  // CHROME_BROWSER_MAGICAN_URL_H_
