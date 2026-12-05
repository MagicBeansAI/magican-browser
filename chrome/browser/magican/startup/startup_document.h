// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_

#include "chrome/common/magican_feed_first.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

namespace content {
class RenderFrameHost;
}

namespace magican::startup {

// Binds the Feed-first bridge for one committed document. Welcome preview
// contents are not registered by the frame binder. Handlers recheck the
// frame and only touch the in-memory session.
void BindFeedFirst(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver);

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_STARTUP_DOCUMENT_H_
