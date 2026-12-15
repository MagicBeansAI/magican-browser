// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_PEER_SIGNIN_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_PEER_SIGNIN_H_

#include "base/memory/weak_ptr.h"

class BrowserWindowInterface;

namespace magican {

// The receiving desktop uses only its selected, native-owned Device Pipe.
bool CanShowPeerSignInInvitations(BrowserWindowInterface& browser);
void ShowPeerSignInInvitations(base::WeakPtr<BrowserWindowInterface> browser);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_MAGICAN_PEER_SIGNIN_H_
