// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "chrome/common/magican_feed_first.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "url/gurl.h"
class Profile;

namespace content {
class NavigationHandle;
class RenderFrameHost;
}

namespace magican::startup {

// Supplies the stable profile identity without needing a renderer document.
void TouchStartupProfile(const Profile& profile);

// Binds the Feed-first bridge for one committed document. Welcome preview
// contents are not registered by the frame binder. Handlers recheck the
// frame and only touch the in-memory session.
void BindFeedFirst(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver);

// AU1.shell.F7 (focusBar): the composer module owns the floor registry and
// startup must not depend on it, so the page-admitted floor focus entry is
// installed here and the feed-first document calls through it. An unset
// resolver refuses, which the page reads as "keep your own composer".
void SetFloorBarFocusResolver(
    base::RepeatingCallback<bool(content::RenderFrameHost&)> resolver);
bool FocusFloorBarFromPage(content::RenderFrameHost& frame);

// AU1.shell.F7 (openFloorDraft): the same split as the floor focus resolver.
// The composer installs the page-admitted draft entry; it resolves the
// window's floor, consumes the gesture and replies true only when the floor
// took custody of the draft. An unset resolver refuses.
using FloorDraftResolver =
    base::RepeatingCallback<void(content::RenderFrameHost&,
                                 const std::string&,
                                 base::OnceCallback<void(bool)>)>;
void SetFloorDraftResolver(FloorDraftResolver resolver);

// Records eligible cross-document link landings before the page can request
// their one-use draft handoff. The renderer supplies no words.
void ObserveFloorLinkLanding(content::NavigationHandle& navigation);
std::optional<GURL> TakeFloorLinkLanding(content::RenderFrameHost& source);

using FloorLinkDraftResolver =
    base::RepeatingCallback<void(content::RenderFrameHost&,
                                 const GURL&,
                                 base::OnceCallback<void(bool)>)>;
void SetFloorLinkDraftResolver(FloorLinkDraftResolver resolver);

using RunBarFocusResolver =
    base::RepeatingCallback<void(content::RenderFrameHost&,
                                 chrome::mojom::RunBarMode,
                                 base::OnceCallback<void(bool)>)>;
void SetRunBarFocusResolver(RunBarFocusResolver resolver);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_
