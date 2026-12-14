// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/theme/magican_theme_document.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/command_line.h"
#include "base/containers/flat_map.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/performance_manager/public/user_tuning/battery_saver_mode_manager.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_theme.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "ui/native_theme/native_theme.h"
#include "ui/native_theme/native_theme_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/helper_appearance.h"
#endif

namespace magican::theme {
namespace {

// Eight accepted SetTheme calls in a rolling second. Further calls are
// ignored and do not change the stored id.
constexpr size_t kThemeCallsPerSecond = 8;

using AmbientState = chrome::mojom::MagicanAmbientState;
using BatterySaver = performance_manager::user_tuning::BatterySaverModeManager;

GURL ResolvedUiOrigin() {
  return chrome::GetMagicanUiOrigin();
}

ThemePickerSession* OwnedPicker(content::RenderFrameHost& frame) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanThemePicker)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame) {
    return nullptr;
  }
  auto* session = PickerSessionForContents(*contents);
  return session && session->Owns(*contents) ? session : nullptr;
}

// Primary main frame of the validated UI origin, on a regular profile.
// Ports such as 3003 are not admitted unless that origin was the validated
// UI origin. Incognito and isolated profiles are not regular profiles.
bool IsAdmittedThemeDocument(content::RenderFrameHost& frame) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) ||
      !frame.IsActive() || !frame.IsInPrimaryMainFrame() ||
      frame.GetParentOrOuterDocument()) {
    return false;
  }
  content::WebContents* contents =
      content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame) {
    return false;
  }
  Profile* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return false;
  }
  const GURL& url = frame.GetLastCommittedURL();
  if (!url.is_valid() ||
      (!url.SchemeIsHTTPOrHTTPS() && !chrome::IsPackagedMagicanUiUrl(url)) ||
      url.has_username() || url.has_password()) {
    return false;
  }
  return url::Origin::Create(ResolvedUiOrigin()).IsSameOriginWith(url) ||
         (IsThemePickerUrl(url) && OwnedPicker(frame)) ||
         IsComposerThemeDocument(*contents, url);
}

bool IsComposerThemeFrame(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  return contents &&
         IsComposerThemeDocument(*contents, frame.GetLastCommittedURL());
}

bool IsLookWriter(content::RenderFrameHost& frame) {
  // Settings keeps its existing paths. The picker page saves only from the
  // picker popover, so a regular tab at that path cannot write the look.
  const std::string path = frame.GetLastCommittedURL().path();
  if (path == "/settings" || path == "/settings/") {
    return true;
  }
  return IsThemePickerUrl(frame.GetLastCommittedURL()) && OwnedPicker(frame);
}

bool IsAdmittedLegacyThemeWriter(content::RenderFrameHost& frame) {
  if (!IsAdmittedThemeDocument(frame) || IsComposerThemeFrame(frame)) {
    return false;
  }
  // The gallery can be served with a trailing slash, query, fragment or an
  // escaped path. Keep it out of the legacy write APIs even in a regular tab.
  const std::string path = base::UnescapeURLComponent(
      frame.GetLastCommittedURL().path(), base::UnescapeRule::NORMAL);
  return base::TrimString(std::string_view(path), "/", base::TRIM_TRAILING) !=
         "/theme-picker";
}

bool SystemPrefersDark() {
  return ui::NativeTheme::GetInstanceForNativeUi()->preferred_color_scheme() ==
         ui::NativeTheme::PreferredColorScheme::kDark;
}

Appearance ResolveCurrentAppearance(Appearance appearance, bool dark) {
  if (!appearance.auto_family.empty()) {
    if (const auto* palette =
            ResolveFramePalette(appearance.auto_family, dark)) {
      appearance.theme = palette->id;
    }
  }
  return appearance;
}

class ThemeCallLimiter {
 public:
  bool Allow() {
    const base::TimeTicks now = base::TimeTicks::Now();
    if (filled_ == kThemeCallsPerSecond &&
        now - stamps_[next_] < base::Seconds(1)) {
      return false;
    }
    stamps_[next_] = now;
    next_ = (next_ + 1) % kThemeCallsPerSecond;
    if (filled_ < kThemeCallsPerSecond) {
      ++filled_;
    }
    return true;
  }

 private:
  std::array<base::TimeTicks, kThemeCallsPerSecond> stamps_{};
  size_t next_ = 0;
  size_t filled_ = 0;
};

class ThemeDocument final
    : public content::DocumentService<chrome::mojom::MagicanTheme>,
      public content::WebContentsObserver,
      public BatterySaver::Observer {
 public:
  ThemeDocument(content::RenderFrameHost& frame,
                mojo::PendingReceiver<chrome::mojom::MagicanTheme> receiver,
                base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key),
        content::WebContentsObserver(
            content::WebContents::FromRenderFrameHost(&frame)) {}

 private:
  ~ThemeDocument() override = default;

  void Probe(ProbeCallback reply) override {
    auto& frame = render_frame_host();
    const bool admitted = IsAdmittedThemeDocument(frame);
    std::move(reply).Run(admitted, admitted && OwnedPicker(frame));
  }

  void SetTheme(const std::string& theme_id) override {
    // The Linux native theme changes through an explicit picker commit.
    // A document's initial default palette cannot replace the desktop theme.
    if (BUILDFLAG(IS_LINUX) ||
        !IsAdmittedLegacyThemeWriter(render_frame_host()) ||
        !limiter_.Allow()) {
      return;
    }
    Profile* profile =
        Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
    ThemeService* service =
        profile ? ThemeServiceFactory::GetForProfile(profile) : nullptr;
    if (!service || ReadAppearance(*profile).committed || HasPreview()) {
      return;
    }
    service->SetMagicanTheme(theme_id);
  }

  // The admitted page's computed tokens and saved motion level. This does
  // not change the frame theme. The helper stores the snapshot for the Orb.
  void PublishAppearance(const std::string& name,
                         const base::flat_map<std::string, std::string>& tokens,
                         const std::string& motion) override {
    if (!IsAdmittedLegacyThemeWriter(render_frame_host()) ||
        !limiter_.Allow() || HasPreview()) {
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (!::magican::helpers::QueueHelperAppearance(name, tokens, motion)) {
      return;
    }
#else
    if (motion != "full" && motion != "calm" && motion != "still") {
      return;
    }
#endif
    auto* profile =
        Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
    profile->GetPrefs()->SetString(kThemeMotionPref, motion);
  }

  void GetPreference(GetPreferenceCallback reply) override {
    Appearance preference;
    if (IsAdmittedThemeDocument(render_frame_host()) && limiter_.Allow()) {
      auto* profile =
          Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
      preference = ResolveCurrentAppearance(
          ReadAppearance(*profile,
                         /*include_frame=*/OwnedPicker(render_frame_host()) ||
                             IsComposerThemeFrame(render_frame_host())),
          SystemPrefersDark());
    }
    std::move(reply).Run(preference.theme, preference.auto_family);
  }

  void SetPreference(const std::string& theme_id,
                     const std::string& auto_family) override {
    if (!IsAdmittedLegacyThemeWriter(render_frame_host()) ||
        !limiter_.Allow()) {
      return;
    }
    CommitAppearance(theme_id, auto_family);
  }

  void PreviewTheme(const std::string& theme_id) override {
    if (auto* session = AdmittedPicker()) {
      session->Preview(theme_id);
    }
  }

  void ClearPreview() override {
    if (auto* session = AdmittedPicker()) {
      session->Clear();
    }
  }

  void ApplyPickerTheme(const std::string& theme_id,
                        const std::string& auto_family,
                        ApplyPickerThemeCallback reply) override {
    if (!AdmittedPicker() || !limiter_.Allow()) {
      std::move(reply).Run(false);
      return;
    }
    std::move(reply).Run(CommitAppearance(theme_id, auto_family));
  }

  void ClosePicker() override {
    if (auto* session = AdmittedPicker()) {
      session->ClosePicker();
    }
  }

  void ReportPickerHeight(int32_t height) override {
    if (auto* session = AdmittedPicker()) {
      session->ReportHeight(height);
    }
  }

  void SetLook(const std::string& look, SetLookCallback reply) override {
    auto& frame = render_frame_host();
    if (!IsAdmittedThemeDocument(frame) || !IsLookWriter(frame) ||
        (look != kStandardLook && look != kTerminalLook) || !limiter_.Allow() ||
        !frame.ConsumeTransientUserActivation()) {
      std::move(reply).Run(false);
      return;
    }
    auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
    const bool saved = SaveLook(*profile->GetPrefs(), look);
    std::move(reply).Run(saved);
  }

  void ObservePreference(
      mojo::PendingRemote<chrome::mojom::MagicanThemeObserver> observer)
      override {
    if (!IsAdmittedThemeDocument(render_frame_host())) {
      return;
    }
    observer_.reset();
    observer_.Bind(std::move(observer));
    if (!pref_changes_.prefs()) {
      auto* profile =
          Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
      pref_changes_.Init(profile->GetPrefs());
      pref_changes_.Add(kAppearancePref,
                        base::BindRepeating(&ThemeDocument::NotifyPreference,
                                            base::Unretained(this)));
      preview_changes_ = ThemePickerSession::ObservePagePreview(
          base::BindRepeating(&ThemeDocument::NotifyPreview,
                              base::Unretained(this)));
      if (auto* tab = tabs::TabInterface::MaybeGetFromContents(
              content::WebContents::FromRenderFrameHost(
                  &render_frame_host()))) {
        tab_detach_ = tab->RegisterWillDetach(base::BindRepeating(
            &ThemeDocument::TabWillDetach, base::Unretained(this)));
        tab_insert_ = tab->RegisterDidInsert(base::BindRepeating(
            &ThemeDocument::TabDidInsert, base::Unretained(this)));
        tab_active_ = tab->IsActivated();
        tab_activate_ = tab->RegisterDidActivate(base::BindRepeating(
            &ThemeDocument::TabDidActivate, base::Unretained(this)));
        tab_deactivate_ = tab->RegisterWillDeactivate(base::BindRepeating(
            &ThemeDocument::TabWillDeactivate, base::Unretained(this)));
        if (BatterySaver::HasInstance()) {
          battery_saver_.Observe(BatterySaver::GetInstance());
        }
      }
    }
    last_look_.clear();
    NotifyLook();
    NotifyPreview();
    last_ambient_.reset();
    NotifyAmbient();
  }

  bool CommitAppearance(const std::string& theme_id,
                        const std::string& auto_family) {
    base::WeakPtr<ThemePickerSession> applying_session;
    if (auto* session = CurrentSession()) {
      applying_session = session->GetWeakPtr();
      session->set_is_applying(true);
    }
    auto* profile =
        Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
    const bool saved = SaveAppearance(*profile, theme_id, auto_family);
    // The synchronous profile notification can close the picker. Only clear
    // the exact session that was present when the commit started.
    if (applying_session) {
      applying_session->set_is_applying(false);
      if (saved) {
        applying_session->Clear();
      }
    }
    return saved;
  }

  ThemePickerSession* CurrentSession() {
    if (tab_detached_) {
      return nullptr;
    }
    auto* contents =
        content::WebContents::FromRenderFrameHost(&render_frame_host());
    return contents ? PickerSessionForContents(*contents) : nullptr;
  }

  ThemePickerSession* AdmittedPicker() {
    return IsAdmittedThemeDocument(render_frame_host())
               ? OwnedPicker(render_frame_host())
               : nullptr;
  }

  bool HasPreview() {
    const auto* session = CurrentSession();
    return session && session->palette();
  }

  void NotifyPreview() {
    if (!observer_ || !IsAdmittedThemeDocument(render_frame_host())) {
      return;
    }
    auto* session = CurrentSession();
    const auto* palette = session ? session->palette() : nullptr;
    const std::string_view id = palette ? palette->id : std::string_view();
    if (id != last_preview_) {
      last_preview_ = id;
      TRACE_EVENT_INSTANT("ui", "ThemePreview.SendToDocument", "theme",
                          id);
      observer_->OnPreviewChanged(last_preview_);
    }
  }

  void TabWillDetach(tabs::TabInterface*, tabs::TabInterface::DetachReason) {
    tab_detached_ = true;
    tab_active_ = false;
    NotifyAmbient();
    NotifyPreview();
  }

  void TabDidInsert(tabs::TabInterface* tab) {
    tab_detached_ = false;
    tab_active_ = tab->IsActivated();
    NotifyAmbient();
    NotifyPreview();
  }

  void TabDidActivate(tabs::TabInterface*) {
    tab_active_ = true;
    NotifyAmbient();
  }

  void TabWillDeactivate(tabs::TabInterface*) {
    tab_active_ = false;
    NotifyAmbient();
  }

  void OnVisibilityChanged(content::Visibility) override { NotifyAmbient(); }

  void OnBatterySaverActiveChanged(bool) override { NotifyAmbient(); }

  void OnBatterySaverModeManagerDestroyed() override {
    battery_saver_.Reset();
    // Recompute with the same no-manager policy used at initial admission;
    // otherwise an earlier saver pause persists until an unrelated event.
    NotifyAmbient();
  }

  void PrimaryPageChanged(content::Page&) override {
    // A BFCache document can miss appearance changes while it is inactive.
    NotifyLook();
    NotifyAmbient();
  }

  void NotifyAmbient() {
    if (!observer_) {
      return;
    }
    AmbientState state = AmbientState::kInactive;
    if (!tab_detached_ && tab_active_ && web_contents() &&
        IsAdmittedThemeDocument(render_frame_host())) {
      const bool visible =
          web_contents()->GetVisibility() == content::Visibility::VISIBLE;
      const auto* battery_saver = battery_saver_.GetSource();
      state =
          visible && (!battery_saver || !battery_saver->IsBatterySaverActive())
              ? AmbientState::kRunning
              : AmbientState::kPaused;
    }
    if (state != last_ambient_) {
      last_ambient_ = state;
      observer_->OnAmbientStateChanged(state);
    }
  }

  void NotifyLook() {
    auto& frame = render_frame_host();
    if (!observer_ || !IsAdmittedThemeDocument(frame)) {
      return;
    }
    auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
    const std::string_view look = ReadLook(*profile->GetPrefs());
    if (look != last_look_) {
      last_look_ = look;
      observer_->OnLookChanged(last_look_);
    }
  }

  void NotifyPreference() {
    NotifyLook();
    if (observer_ && IsAdmittedThemeDocument(render_frame_host())) {
      observer_->OnPreferenceChanged();
    }
  }

  ThemeCallLimiter limiter_;
  mojo::Remote<chrome::mojom::MagicanThemeObserver> observer_;
  PrefChangeRegistrar pref_changes_;
  base::CallbackListSubscription preview_changes_;
  base::CallbackListSubscription tab_detach_;
  base::CallbackListSubscription tab_insert_;
  base::CallbackListSubscription tab_activate_;
  base::CallbackListSubscription tab_deactivate_;
  base::ScopedObservation<BatterySaver, BatterySaver::Observer> battery_saver_{
      this};
  std::optional<AmbientState> last_ambient_;
  bool tab_active_ = false;
  std::string last_preview_;
  std::string last_look_;
  bool tab_detached_ = false;
};

}  // namespace

Appearance ReadAppearance(Profile& profile, bool include_frame) {
  const auto& value = profile.GetPrefs()->GetDict(kAppearancePref);
  if (const auto* theme = value.FindString("theme");
      theme && FindFramePalette(*theme)) {
    const auto* auto_family = value.FindString("autoFamily");
    return {*theme, auto_family ? *auto_family : std::string(), true};
  }
  if (!include_frame) {
    return {};
  }
  const auto& frame = profile.GetPrefs()->GetString(kThemeIdPref);
  return {FindFramePalette(frame) ? frame : kDefaultThemeId, std::string(),
          false};
}

base::DictValue ProfileAppearanceValue(Profile& profile) {
  const bool dark = SystemPrefersDark();
  // Native notifications can arrive before ThemeService writes the Auto
  // variant.
  const auto preference = ResolveCurrentAppearance(
      ReadAppearance(profile, /*include_frame=*/true), dark);
  return base::DictValue()
      .Set("theme", preference.theme)
      .Set("autoFamily", preference.auto_family)
      .Set("committed", preference.committed)
      .Set("systemDark", dark)
      .Set("look", ReadLook(*profile.GetPrefs()));
}

class ProfileAppearanceObservation::Subscription
    : public ui::NativeThemeObserver {
 public:
  Subscription(Profile& profile, base::RepeatingClosure notify)
      : notify_(std::move(notify)) {
    prefs_.Init(profile.GetPrefs());
    prefs_.Add(kAppearancePref, notify_);
    native_.Observe(ui::NativeTheme::GetInstanceForNativeUi());
  }

  void OnNativeThemeUpdated(ui::NativeTheme*) override { notify_.Run(); }

 private:
  const base::RepeatingClosure notify_;
  PrefChangeRegistrar prefs_;
  base::ScopedObservation<ui::NativeTheme, ui::NativeThemeObserver> native_{
      this};
};

ProfileAppearanceObservation::ProfileAppearanceObservation(
    Profile& profile,
    base::RepeatingClosure notify)
    : subscription_(std::make_unique<Subscription>(profile, std::move(notify))) {}

ProfileAppearanceObservation::~ProfileAppearanceObservation() = default;

bool SaveAppearance(Profile& profile,
                    std::string_view theme_id,
                    std::string_view auto_family) {
  if (theme_id.size() > kMaxThemeIdLength ||
      auto_family.size() > kMaxThemeIdLength) {
    return false;
  }
  if (!auto_family.empty()) {
    const auto* light = ResolveFramePalette(auto_family, /*dark=*/false);
    const auto* dark = ResolveFramePalette(auto_family, /*dark=*/true);
    if (!light || !dark || (theme_id != light->id && theme_id != dark->id)) {
      return false;
    }
    theme_id = SystemPrefersDark() ? dark->id : light->id;
  }
  auto* service = ThemeServiceFactory::GetForProfile(&profile);
  if (!service || !service->SetMagicanTheme(theme_id)) {
    return false;
  }
  ScopedDictPrefUpdate update(profile.GetPrefs(), kAppearancePref);
  update->Set("theme", theme_id);
  update->Set("autoFamily", auto_family);
  return true;
}

void BindTheme(content::RenderFrameHost* frame,
               mojo::PendingReceiver<chrome::mojom::MagicanTheme> receiver) {
  if (!frame || !IsAdmittedThemeDocument(*frame)) {
    return;
  }
  base::MakeSelfDeleting<ThemeDocument>(*frame, std::move(receiver));
}

}  // namespace magican::theme
