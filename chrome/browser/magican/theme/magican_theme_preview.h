// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_PREVIEW_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_PREVIEW_H_

#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"

class BrowserWindowInterface;
class GURL;

namespace content {
class NavigationThrottleRegistry;
class WebContents;
}  // namespace content

namespace magican::theme {

struct FramePalette;

// One session per browser-owned picker bubble. The window has no preview
// outside this lifetime, and the session never writes profile preferences.
class ThemePickerSession {
 public:
  DECLARE_USER_DATA(ThemePickerSession);

  ThemePickerSession(ui::UnownedUserDataHost& window,
                     content::WebContents* picker,
                     base::RepeatingClosure close,
                     base::RepeatingCallback<void(int)> resize);
  ~ThemePickerSession();

  bool Owns(const content::WebContents& contents) const;
  const FramePalette* palette() const { return palette_; }
  bool is_applying() const { return is_applying_; }
  void set_is_applying(bool applying) { is_applying_ = applying; }
  base::WeakPtr<ThemePickerSession> GetWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }
  content::WebContents* picker_for_testing() const { return picker_; }
  void Preview(std::string_view theme_id);
  void Clear();
  void ClosePicker();
  void ReportHeight(int height);

  // Documents resolve their current window on notification, so a tab moved to
  // another window cannot keep receiving previews from its old owner.
  static base::CallbackListSubscription ObservePagePreview(
      base::RepeatingClosure notify);

  static base::CallbackListSubscription Observe(base::RepeatingClosure notify);

 private:
  void Notify();

  ui::ScopedUnownedUserData<ThemePickerSession> registration_;
  const raw_ptr<content::WebContents> picker_;
  base::RepeatingClosure close_;
  const base::RepeatingCallback<void(int)> resize_;
  raw_ptr<const FramePalette> palette_ = nullptr;
  bool is_applying_ = false;
  base::WeakPtrFactory<ThemePickerSession> weak_factory_{this};
};

// Tab documents resolve their owner through TabInterface. Browser-owned
// surfaces without a tab use an explicit weak window association.
void AssociateThemeWindow(content::WebContents& contents,
                          BrowserWindowInterface& window,
                          bool is_picker = false);
// A dock follows its own window. A floating composer has no browser window
// and follows the active preview in its regular profile.
void AssociateComposerTheme(content::WebContents& contents,
                            BrowserWindowInterface* window);
bool IsComposerThemeDocument(content::WebContents& contents, const GURL& url);
bool IsThemePickerUrl(const GURL& url);
void MaybeAddThemePickerNavigationThrottle(
    content::NavigationThrottleRegistry& registry);
ThemePickerSession* PickerSessionForContents(content::WebContents& contents);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_PREVIEW_H_
