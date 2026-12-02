// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_FOREIGN_DEVTOOLS_STATE_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_FOREIGN_DEVTOOLS_STATE_H_

#include <cstddef>

#include "base/callback_list.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "content/public/browser/web_contents_user_data.h"

namespace magican::wheel {

// UI-sequence projection of external debugger sessions onto a WebContents.
class ForeignDevToolsState
    : public content::WebContentsUserData<ForeignDevToolsState> {
 public:
  ~ForeignDevToolsState() override;

  bool attached() const { return attachments_ != 0; }
  [[nodiscard]] base::ScopedClosureRunner AddAttachment();
  base::CallbackListSubscription RegisterChangedCallback(
      base::RepeatingClosure callback);

 private:
  friend class content::WebContentsUserData<ForeignDevToolsState>;
  explicit ForeignDevToolsState(content::WebContents* contents);

  void RemoveAttachment();
  void ScheduleNotification();
  void Notify();

  size_t attachments_ = 0;
  bool notification_scheduled_ = false;
  base::RepeatingClosureList changed_;
  base::WeakPtrFactory<ForeignDevToolsState> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_FOREIGN_DEVTOOLS_STATE_H_
