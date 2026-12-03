// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_ANDROID_OBSERVATION_ROUTE_H_
#define CHROME_BROWSER_MAGICAN_HOST_ANDROID_OBSERVATION_ROUTE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "chrome/browser/magican/host/native_route_reply.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::host {

// The two trust modes Web Settings may select (tray.rs:1541-1544).
inline constexpr char kPlayIntegrityTrust[] = "play_integrity";
inline constexpr char kOwnerPinnedTrust[] = "owner_pinned_private_build";

// Desktop's trusted_local_settings_origin (host_gateway.rs:3790-3813): the
// request's one Origin header, returned as sent, when it is plain http on a
// loopback host at the engine port or the configured UI port. nullopt
// otherwise, including for a repeated Origin header. `head` is the request
// line and header lines, already framed by ParseGatewayRequestHead.
std::optional<std::string> TrustedLocalSettingsOrigin(
    std::string_view head,
    const settings::RouteSettings& settings);

// Shell startup installs the opener. The gateway accept thread runs it with a
// reviewed trust mode. It copies the mode, posts to the UI thread, and
// returns whether the post was made, without waiting. The UI thread records
// the request and opens the browser's own approval page, where only a user
// gesture approves it. An empty callback clears the hook.
using AndroidObservationOpener =
    base::RepeatingCallback<bool(std::string_view trust_mode)>;
void SetAndroidObservationOpener(AndroidObservationOpener opener);

// POST /host/ui/android-observation?trust=<mode>. nullopt for every other
// method and path. `frame` is the whole admitted request. The route is token
// exempt, so the configured local Web Settings origin is the only caller it
// answers, with that origin in Access-Control-Allow-Origin. 200
// {"opened":true} once the approval page is posted, 400 for a missing or
// unknown trust mode or a body, 403 for any other origin, and 503 when no
// browser window can show the approval. The route stays out of
// kCheckedRoutes until P2-12, so Desktop keeps serving it.
std::optional<RouteReply> ReplyForAndroidObservation(
    std::string_view method,
    std::string_view path,
    std::string_view frame,
    const settings::RouteSettings& settings);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_ANDROID_OBSERVATION_ROUTE_H_
