// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_APP_TAPE_PLAYBACK_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_APP_TAPE_PLAYBACK_H_

#include <map>
#include <memory>

#include "base/memory/raw_ref.h"
#include "chrome/browser/magican/automation/automation_session.h"

namespace magican::automation {

// All stages live on the browser UI sequence and the exact verified Main
// connection that asked the owner for approval.
class AppTapePlaybackController {
 public:
  explicit AppTapePlaybackController(LaneRegistry& registry);
  ~AppTapePlaybackController();

  void Handle(AutomationSession& session,
              BrowserLevelAction action,
              const base::DictValue& params,
              AutomationHost::ControlReply reply);
  void Forget(AutomationSession* session);

 private:
  class Playback;
  const raw_ref<LaneRegistry> registry_;
  std::map<AutomationSession*, std::unique_ptr<Playback>> playbacks_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_APP_TAPE_PLAYBACK_H_
