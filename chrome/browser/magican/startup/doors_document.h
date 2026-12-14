// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_DOORS_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_DOORS_DOCUMENT_H_

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::startup {

// The native Home window uses its actual browser owner for workspace identity.
void RegisterDoorsDocument(content::WebContents& contents,
                           BrowserWindowInterface& window);
BrowserWindowInterface* DoorsOwnerForDocument(content::RenderFrameHost& frame);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_DOORS_DOCUMENT_H_
