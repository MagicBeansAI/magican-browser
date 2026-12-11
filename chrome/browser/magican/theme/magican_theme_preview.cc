// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_theme_preview.h"

#include <memory>
#include <string_view>
#include <utility>

#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/trace_event/trace_event.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"

namespace magican::theme {
namespace {

class ThemeWindowTag : public content::WebContentsUserData<ThemeWindowTag> {
 public:
  BrowserWindowInterface* window() const { return window_.get(); }
  enum class Surface { kWindow, kPicker, kDockedComposer, kFloatingComposer };
  Surface surface() const { return surface_; }

 private:
  friend class content::WebContentsUserData<ThemeWindowTag>;
  ThemeWindowTag(content::WebContents* contents,
                 BrowserWindowInterface* window,
                 Surface surface)
      : WebContentsUserData(*contents),
        window_(window ? window->GetWeakPtr() : nullptr),
        surface_(surface) {}

  const base::WeakPtr<BrowserWindowInterface> window_;
  const Surface surface_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(ThemeWindowTag);

class PickerNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit PickerNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : NavigationThrottle(registry) {}
  ~PickerNavigationThrottle() override = default;

  ThrottleCheckResult WillStartRequest() override { return Check(); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return Check(); }

  const char* GetNameForLogging() override {
    return "MagicanThemePickerNavigationThrottle";
  }

 private:
  ThrottleCheckResult Check() {
    return navigation_handle()->IsInPrimaryMainFrame() &&
                   IsThemePickerUrl(navigation_handle()->GetURL())
               ? PROCEED
               : CANCEL_AND_IGNORE;
  }
};

base::RepeatingClosureList& Observers() {
  static base::NoDestructor<base::RepeatingClosureList> observers;
  return *observers;
}

base::RepeatingClosureList& PageObservers() {
  static base::NoDestructor<base::RepeatingClosureList> observers;
  return *observers;
}

}  // namespace

DEFINE_USER_DATA(ThemePickerSession);

ThemePickerSession::ThemePickerSession(
    ui::UnownedUserDataHost& window,
    content::WebContents* picker,
    base::RepeatingClosure close,
    base::RepeatingCallback<void(int)> resize)
    : registration_(window, *this),
      picker_(picker),
      close_(std::move(close)),
      resize_(std::move(resize)) {}

ThemePickerSession::~ThemePickerSession() {
  Clear();
}

bool ThemePickerSession::Owns(const content::WebContents& contents) const {
  return picker_ == &contents;
}

void ThemePickerSession::Preview(std::string_view theme_id) {
  if (theme_id.size() > kMaxThemeIdLength) {
    return;
  }
  const auto* palette = FindFramePalette(theme_id);
  if (!palette || palette == palette_) {
    return;
  }
  palette_ = palette;
  Notify();
}

void ThemePickerSession::Clear() {
  if (palette_) {
    palette_ = nullptr;
    Notify();
  }
}

void ThemePickerSession::ClosePicker() {
  // Closing the widget can delete the session synchronously.
  if (auto close = std::exchange(close_, {})) {
    close.Run();
  }
}

void ThemePickerSession::ReportHeight(int height) {
  auto resize = resize_;
  if (height > 0 && resize) {
    resize.Run(height);
  }
}

// static
base::CallbackListSubscription ThemePickerSession::Observe(
    base::RepeatingClosure notify) {
  return Observers().Add(std::move(notify));
}

base::CallbackListSubscription ThemePickerSession::ObservePagePreview(
    base::RepeatingClosure notify) {
  return PageObservers().Add(std::move(notify));
}

void ThemePickerSession::Notify() {
  TRACE_EVENT_INSTANT("ui", "ThemePreview.Publish", "theme",
                      palette_ ? palette_->id : std::string_view());
  // Queue document updates before the native frame captures its old palette.
  PageObservers().Notify();
  Observers().Notify();
}

void AssociateThemeWindow(content::WebContents& contents,
                          BrowserWindowInterface& window,
                          bool is_picker) {
  ThemeWindowTag::CreateForWebContents(&contents, &window,
                                       is_picker
                                           ? ThemeWindowTag::Surface::kPicker
                                           : ThemeWindowTag::Surface::kWindow);
}

void AssociateComposerTheme(content::WebContents& contents,
                            BrowserWindowInterface* window) {
  ThemeWindowTag::CreateForWebContents(
      &contents, window,
      window ? ThemeWindowTag::Surface::kDockedComposer
             : ThemeWindowTag::Surface::kFloatingComposer);
}

bool IsComposerThemeDocument(content::WebContents& contents, const GURL& url) {
  const auto* tag = ThemeWindowTag::FromWebContents(&contents);
  return tag &&
         (tag->surface() == ThemeWindowTag::Surface::kDockedComposer ||
          tag->surface() == ThemeWindowTag::Surface::kFloatingComposer) &&
         chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/composer";
}

bool IsThemePickerUrl(const GURL& url) {
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/theme-picker" &&
         !url.has_query() && !url.has_ref();
}

void MaybeAddThemePickerNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  const auto* tag = ThemeWindowTag::FromWebContents(
      registry.GetNavigationHandle().GetWebContents());
  if (tag && tag->surface() == ThemeWindowTag::Surface::kPicker) {
    registry.AddThrottle(std::make_unique<PickerNavigationThrottle>(registry));
  }
}

ThemePickerSession* PickerSessionForContents(content::WebContents& contents) {
  BrowserWindowInterface* window = nullptr;
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents)) {
    window = tab->GetBrowserWindowInterface();
  } else if (auto* tag = ThemeWindowTag::FromWebContents(&contents)) {
    if (tag->surface() == ThemeWindowTag::Surface::kFloatingComposer) {
      const auto* profile =
          Profile::FromBrowserContext(contents.GetBrowserContext());
      ThemePickerSession* preview = nullptr;
      if (auto* browsers = GlobalBrowserCollection::GetInstance()) {
        browsers->ForEach(
            [&](BrowserWindowInterface* candidate) {
              if (candidate->GetProfile() != profile ||
                  candidate->IsDeleteScheduled()) {
                return true;
              }
              auto* session =
                  ThemePickerSession::Get(candidate->GetUnownedUserDataHost());
              if (session && session->palette()) {
                preview = session;
                return false;
              }
              return true;
            },
            BrowserCollection::Order::kActivation);
      }
      return preview;
    }
    window = tag->window();
  }
  return window ? ThemePickerSession::Get(window->GetUnownedUserDataHost())
                : nullptr;
}

}  // namespace magican::theme
