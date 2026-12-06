// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_UI_H_
#define CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_UI_H_

#include <string_view>

#include "base/files/file_path.h"
#include "base/values.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"

class Profile;

namespace magican::android_observation {

inline constexpr char kAndroidObservationHost[] = "magican-android-observation";
inline constexpr char kAndroidObservationUrl[] =
    "chrome://magican-android-observation/";

// UI thread. Pins the trust mode and nonce to the profile that opens the
// trusted approval page. An unanswered request lapses after 10 minutes or
// when that profile's last approval page closes.
bool RequestApproval(Profile& profile, std::string_view trust_mode);

// The browser's trusted Android observation approval page. Approve and
// Cancel act only on the page's own committed URL with a consumed user
// activation, which a web page, the host gateway or the restricted
// automation client cannot supply (automation refuses chrome:// targets),
// and only on the request whose nonce the page displayed and echoes.
class AndroidObservationUI : public content::WebUIController {
 public:
  explicit AndroidObservationUI(content::WebUI* web_ui);
  ~AndroidObservationUI() override;

 private:
  enum class Action { kApprove, kCancel };

  void SendStatus(const base::ListValue&);
  void HandleAction(Action action, const base::ListValue&);

  base::FilePath profile_path_;
};

class AndroidObservationUIConfig final
    : public content::DefaultWebUIConfig<AndroidObservationUI> {
 public:
  AndroidObservationUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* context) override;
};

}  // namespace magican::android_observation

#endif  // CHROME_BROWSER_MAGICAN_ANDROID_OBSERVATION_ANDROID_OBSERVATION_UI_H_
