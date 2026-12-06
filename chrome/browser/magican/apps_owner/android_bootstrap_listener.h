// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_LISTENER_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_LISTENER_H_

namespace magican::apps_owner {

// Start from the default browser only. The worker owns the socket and its
// identity. Application termination closes its admission wake descriptor.
void MaybeStartAndroidBootstrapListener();

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_ANDROID_BOOTSTRAP_LISTENER_H_
