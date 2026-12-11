// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_BROWSER_UI_MAGICAN_ABOUT_VERSIONS_H_
#define CHROME_BROWSER_MAGICAN_BROWSER_UI_MAGICAN_ABOUT_VERSIONS_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/values.h"

namespace network {
class SimpleURLLoader;
}

class Profile;

namespace magican::browser_ui {

// Versions shown on chrome://settings/help. Empty means that part is unknown.
struct MagicanAboutVersions {
  std::string ui;
  std::string engine;
  std::string build;
};

// A single version token: letters, digits, and . _ + -. Empty when `raw` is
// missing or not that shape.
std::string NormalizeVersionToken(std::string_view raw);

// Engine and build from a GET /health body. Does not set `ui`.
MagicanAboutVersions VersionsFromHealthBody(std::string_view body);

base::DictValue MagicanAboutVersionDict(const MagicanAboutVersions& versions);

// Engine and build from `body`, plus the packaged UI version.
base::DictValue CurrentMagicanAboutVersionDict(std::string_view body);

// Starts GET /health on the local engine. The caller owns the returned loader
// and must outlive the callback. A null return means the request was not
// started and `callback` is not run. The dict always includes ui, engine, and
// build; an unknown part is an empty string.
std::unique_ptr<network::SimpleURLLoader> FetchMagicanAboutVersions(
    Profile* profile,
    base::OnceCallback<void(base::DictValue)> callback);

}  // namespace magican::browser_ui

#endif  // CHROME_BROWSER_MAGICAN_BROWSER_UI_MAGICAN_ABOUT_VERSIONS_H_
