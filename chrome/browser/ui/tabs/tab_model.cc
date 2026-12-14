// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_model.h"

#include <memory>
#include <string>
#include <string_view>

#include "base/auto_reset.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/ptr_util.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/sessions/session_tab_helper_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_features.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/features.h"
#include "chrome/browser/ui/tabs/public/tab_dialog_manager.h"
#include "chrome/browser/ui/tabs/public/tab_features.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/browser/ui/ui_features.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/split_tab_collection.h"
#include "components/tabs/public/tab_collection.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_group_tab_collection.h"
#include "components/web_modal/modal_dialog_host.h"
#include "components/web_modal/web_contents_modal_dialog_host.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "third_party/perfetto/include/perfetto/tracing/traced_value.h"
#include "ui/events/keycodes/dom/dom_key.h"
#include "ui/views/widget/native_widget.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "ui/views/window/dialog_delegate.h"

namespace tabs {

namespace {

bool g_disable_tab_feature_initialization = false;

}  // namespace

TabModel::TabModel(std::unique_ptr<content::WebContents> contents,
                   TabStripModel* soon_to_be_owning_model)
    : contents_owned_(std::move(contents)),
      contents_(contents_owned_.get()),
      soon_to_be_owning_model_(soon_to_be_owning_model) {
  tabs::TabLookupFromWebContents::CreateForWebContents(contents_, this);

  CreateSessionServiceTabHelper(contents_);
  tab_features_ = std::make_unique<TabFeatures>();
  const SessionID session_id = sessions::SessionTabHelper::IdForTab(contents_);
  CHECK(session_id.is_valid());
  SetSessionId(session_id.id());

  // Once tabs are pulled into a standalone module, TabFeatures and its
  // initialization will need to be delegated back to the main module.
  if (!g_disable_tab_feature_initialization) {
    tab_features_->Init(
        *this, Profile::FromBrowserContext(contents_->GetBrowserContext()));
  }
}

bool TabModel::IsMagicanOwned() const {
  return magican_owned_;
}

bool TabModel::IsMagicanTabFinished() const {
  return magican_finished_;
}

bool TabModel::IsMagicanTabHandOffShowing() const {
  return magican_handoff_timer_.IsRunning();
}

bool TabModel::SkipsArrivalRise() const {
  return skips_arrival_rise_;
}

void TabModel::SetSkipsArrivalRise(bool skip, base::PassKey<TabStripModel>) {
  skips_arrival_rise_ = skip;
}

bool TabModel::AdmitsArrivalRise() const {
  return admits_arrival_rise_;
}

void TabModel::SetAdmitsArrivalRise(bool admit, base::PassKey<TabStripModel>) {
  admits_arrival_rise_ = admit;
}

bool TabModel::HasEnteredStrip() const {
  return entered_strip_;
}

void TabModel::MarkEnteredStrip(base::PassKey<TabStripModel>) {
  entered_strip_ = true;
}

void TabModel::MarkMagicanTabFinished(bool finished) {
  if (magican_owned_ && magican_finished_ != finished) {
    magican_finished_ = finished;
    if (finished) {
      ArmMagicanRest();
    } else {
      magican_finished_execution_id_.clear();
      magican_rest_timer_.Stop();
    }
    PersistMagicanOwnership();
    magican_ownership_changed_.Notify();
  }
}

void TabModel::MarkMagicanRunFinished(bool finished,
                                      std::string_view execution_id) {
  // A status with no id names no run: it neither moves the tab to another
  // run nor finishes one.
  if (!magican_owned_ || execution_id.empty()) {
    return;
  }
  if (!finished) {
    // A live status names the run this tab shows from now on.
    magican_run_execution_id_ = std::string(execution_id);
    MarkMagicanTabFinished(false);
    return;
  }
  // A late, unrelated or earlier run's completion is not this tab's finish,
  // and a repeat of a finish is not a new edge.
  if (magican_finished_ || (!magican_run_execution_id_.empty() &&
                            execution_id != magican_run_execution_id_)) {
    return;
  }
  magican_run_execution_id_ = std::string(execution_id);
  // Set before the notify, so the views read the run that finished.
  magican_finished_execution_id_ = std::string(execution_id);
  MarkMagicanTabFinished(true);
}

std::string TabModel::MagicanFinishedExecutionId() const {
  return magican_finished_execution_id_;
}

base::CallbackListSubscription TabModel::RegisterMagicanOwnershipChanged(
    base::RepeatingClosure callback) {
  return magican_ownership_changed_.Add(std::move(callback));
}

void TabModel::SetMagicanOwned(bool owned, base::PassKey<TabStripModel>) {
  const bool handoff = magican_owned_ && !owned;
  magican_handoff_timer_.Stop();
  if (handoff) {
    const auto* prefs = GetProfile()->GetPrefs();
    const auto* motion_pref =
        prefs->FindPreference(magican::theme::kThemeMotionPref);
    const std::string_view mode =
        motion_pref ? prefs->GetString(magican::theme::kThemeMotionPref)
                    : std::string_view();
    const auto level = magican::motion::ResolveLevel(
        mode, !motion_pref || motion_pref->IsDefaultValue(),
        magican::motion::SystemRequestsStill());
    const auto duration = magican::motion::DurationFor(
        level, level == magican::motion::Level::kCalm
                   ? magican::motion::kDurQuick
                   : magican::motion::kDurHandoff);
    if (duration.is_positive()) {
      magican_handoff_timer_.Start(
          FROM_HERE, duration,
          base::BindOnce(
              [](TabModel* tab) { tab->magican_ownership_changed_.Notify(); },
              base::Unretained(this)));
    }
  }
  magican_owned_ = owned;
  magican_finished_ = false;
  magican_run_execution_id_.clear();
  magican_finished_execution_id_.clear();
  magican_rest_timer_.Stop();
}

void TabModel::NotifyMagicanOwnershipChanged(base::PassKey<TabStripModel>) {
  PersistMagicanOwnership();
  magican_ownership_changed_.Notify();
}

void TabModel::PersistMagicanOwnership() {
  auto* session_tab = sessions::SessionTabHelper::FromWebContents(contents_);
  if (auto* service =
          SessionServiceFactory::GetForProfileIfExisting(GetProfile());
      service && session_tab && session_tab->window_id().is_valid()) {
    service->AddTabExtraData(
        session_tab->window_id(), session_tab->session_id(),
        kMagicanOwnershipSessionKey, MagicanOwnershipSessionValue());
  }
}

void TabModel::ArmMagicanRest() {
  magican_rest_timer_.Start(FROM_HERE, base::Days(1), this,
                            &TabModel::RestFinishedMagicanGroup);
}

void TabModel::RestFinishedMagicanGroup() {
  if (!owning_model_ || !magican_owned_ || !magican_finished_ || !group_ ||
      IsActivated() || !owning_model_->group_model()) {
    return;
  }
  const auto* group = owning_model_->group_model()->GetTabGroup(*group_);
  if (!group || group->visual_data()->is_collapsed()) {
    return;
  }
  // Fold the saved task group without closing any tab. If someone is still
  // using one of its pages, that tab's own timer will retry after it leaves the
  // foreground.
  const auto range = group->ListTabs();
  for (auto i = range.start(); i < range.end(); ++i) {
    const auto* tab = owning_model_->GetTabAtIndex(i);
    if (tab->IsActivated() || !tab->IsMagicanTabFinished() ||
        base::TimeTicks::Now() - tab->GetContents()->GetLastActiveTimeTicks() <
            base::Days(1)) {
      return;
    }
  }
  const auto* visuals = group->visual_data();
  owning_model_->ChangeTabGroupVisuals(
      *group_,
      tab_groups::TabGroupVisualData(visuals->title(), visuals->color(),
                                     /*is_collapsed=*/true),
      /*is_customized=*/false);
}

void TabModel::DidGetUserInteraction(const blink::WebInputEvent& event) {
  if (!magican_owned_ || !IsActivated() ||
      (event.GetType() != blink::WebInputEvent::Type::kRawKeyDown &&
       event.GetType() != blink::WebInputEvent::Type::kKeyDown) ||
      (event.GetModifiers() &
       (blink::WebInputEvent::kFromMagican |
        blink::WebInputEvent::kFromDebugger |
        blink::WebInputEvent::kControlKey | blink::WebInputEvent::kMetaKey))) {
    return;
  }
  const auto& keyboard_event =
      static_cast<const blink::WebKeyboardEvent&>(event);
  const ui::DomKey key(keyboard_event.dom_key);
  if (keyboard_event.is_browser_shortcut || keyboard_event.is_system_key ||
      !key.IsCharacter() || !contents_->IsFocusedElementEditable()) {
    return;
  }
  // A Unicode control, such as DEL, still does not insert text.
  const uint32_t character = key.ToCharacter();
  if (character < 0x20 || (character >= 0x7f && character <= 0x9f)) {
    return;
  }
  // Model moves can dispatch observers. Leave the input notification before
  // reordering, and keep the decision tied to the page that received the key.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&TabModel::HandOffAfterTyping, weak_factory_.GetWeakPtr(),
                     contents_->GetWeakPtr(),
                     contents_->GetPrimaryMainFrame()->GetNavigationId()));
}

void TabModel::HandOffAfterTyping(base::WeakPtr<content::WebContents> contents,
                                  int64_t navigation_id) {
  if (owning_model_ && contents && contents.get() == contents_.get() &&
      contents_->GetPrimaryMainFrame()->GetNavigationId() == navigation_id) {
    owning_model_->SetMagicanTabOwnership(*this, false);
  }
}

TabModel::~TabModel() {
  contents_->RemoveUserData(tabs::TabLookupFromWebContents::UserDataKey());
}

void TabModel::OnAddedToModel(TabStripModel* owning_model) {
  soon_to_be_owning_model_ = nullptr;
  CHECK(!owning_model_);
  CHECK(owning_model);
  owning_model_ = owning_model;

  // Being detached is equivalent to being in the background. So after
  // detachment, if the tab is in the foreground, we must send a notification.
  if (IsActivated()) {
    did_enter_foreground_callback_list_.Notify(this);
  }

  // Set up visibility observers.
  WebContentsObserver::Observe(contents_);
  OnVisibilityChanged(contents_->GetVisibility());
}

void TabModel::OnRemovedFromModel() {
  // Going through each field here:
  // Keep `contents_`, obviously.

  owning_model_ = nullptr;

  // At this point tab is detached.
  will_be_detaching_ = false;

  // Opener stuff doesn't make sense to transfer between browsers.
  opener_handle_ = tabs::TabHandle::Null();
  reset_opener_on_active_tab_change_ = false;

  // Blocked state is preserved, at
  // least in some cases, but for now let's leave that to the existing
  // mechanisms that were handling that.
  // TODO(tbergquist): Decide whether to stick with this approach or not.
  blocked_ = false;

  // Remove visibility observers.
  WebContentsObserver::Observe(nullptr);
}

tabs::TabInterface* TabModel::opener() const {
  return opener_handle_.Get();
}

void TabModel::set_opener(tabs::TabInterface* opener) {
  opener_handle_ = opener ? opener->GetHandle() : tabs::TabHandle::Null();
}

TabCollection* TabModel::GetParentCollection(
    base::PassKey<TabCollection>) const {
  return parent_collection_;
}

const TabCollection* TabModel::GetParentCollection() const {
  return parent_collection_;
}

void TabModel::OnReparented(TabCollection* parent,
                            base::PassKey<TabCollection> passkey) {
  parent_collection_ = parent;
  OnAncestorChanged(passkey);
}

void TabModel::OnAncestorChanged(base::PassKey<TabCollection> passkey) {
  // Do not update the properties twice during an operation in tab_collection.
  // `will_be_detaching_` is needed to update properties when a tab is being
  // removed from the model to differentiate it from an intermediate step of a
  // move.
  if (parent_collection_ || will_be_detaching_) {
    UpdateProperties();
  }
}

void TabModel::SetPinned(bool pinned) {
  if (pinned_ == pinned) {
    return;
  }

  pinned_ = pinned;
  pinned_state_changed_callback_list_.Notify(this, pinned_);
}

void TabModel::SetGroup(std::optional<tab_groups::TabGroupId> group) {
  if (group_ == group) {
    return;
  }

  group_ = group;
  group_changed_callback_list_.Notify(this, group_);
}

void TabModel::SetBlocked(bool blocked) {
  if (blocked_ == blocked) {
    return;
  }

  blocked_ = blocked;
  blocked_state_changed_callback_list_.Notify(this, blocked_);
}

void TabModel::WillBecomeHidden(base::PassKey<TabStripModel>) {
  will_become_hidden_callback_list_.Notify(this);
}

void TabModel::WillDeactivate(base::PassKey<TabStripModel>) {
  if (magican_finished_) {
    ArmMagicanRest();
  }
  will_deactivate_callback_list_.Notify(this);
}

void TabModel::WillDetach(base::PassKey<TabStripModel>,
                          tabs::TabInterface::DetachReason reason) {
  will_be_detaching_ = true;
  will_detach_callback_list_.Notify(this, reason);
}

void TabModel::DidInsert(base::PassKey<TabStripModel>) {
  did_insert_callback_list_.Notify(this);
}

base::WeakPtr<TabInterface> TabModel::GetWeakPtr() {
  return weak_factory_.GetWeakPtr();
}

content::WebContents* TabModel::GetContents() const {
  return contents_;
}

void TabModel::LoadIfNeeded() {
  if (contents_ && contents_->GetController().NeedsReload()) {
    contents_->GetController().LoadIfNecessary();
  }
}

std::u16string TabModel::GetTitle() const {
  return contents_ ? contents_->GetTitle() : std::u16string();
}

GURL TabModel::GetURL() const {
  return contents_ ? contents_->GetLastCommittedURL() : GURL();
}

base::Time TabModel::GetLastActiveTime() const {
  return contents_ ? contents_->GetLastActiveTime() : base::Time();
}

Profile* TabModel::GetProfile() const {
  return Profile::FromBrowserContext(contents_->GetBrowserContext());
}

base::CallbackListSubscription TabModel::RegisterWillDiscardContents(
    TabInterface::WillDiscardContentsCallback callback) {
  return will_discard_contents_callback_list_.Add(std::move(callback));
}

bool TabModel::IsActivated() const {
  // TODO(crbug.com/407148703): Remove the `owning_model_` check once clients of
  // TabInterface::MaybeGetFromContents() have been removed.
  return owning_model_ && GetModelForTabInterface()->GetActiveTab() == this;
}

base::CallbackListSubscription TabModel::RegisterDidActivate(
    TabInterface::DidActivateCallback callback) {
  return did_enter_foreground_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterWillDeactivate(
    TabInterface::WillDeactivateCallback callback) {
  return will_deactivate_callback_list_.Add(std::move(callback));
}

bool TabModel::IsVisible() const {
  return visible_;
}

bool TabModel::IsSelected() const {
  TabStripModel* tab_strip = GetModelForTabInterface();
  const int index = tab_strip->GetIndexOfTab(this);
  return GetModelForTabInterface()->IsTabSelected(index);
}

base::CallbackListSubscription TabModel::RegisterDidBecomeVisible(
    TabInterface::DidBecomeVisibleCallback callback) {
  return did_become_visible_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterWillBecomeHidden(
    TabInterface::WillBecomeHiddenCallback callback) {
  return will_become_hidden_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterWillDetach(
    TabInterface::WillDetach callback) {
  return will_detach_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterDidInsert(
    TabInterface::DidInsertCallback callback) {
  return did_insert_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterPinnedStateChanged(
    TabInterface::PinnedStateChangedCallback callback) {
  return pinned_state_changed_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterGroupChanged(
    TabInterface::GroupChangedCallback callback) {
  return group_changed_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterSplitChanged(
    base::RepeatingClosure callback) {
  return split_changed_callback_list_.Add(std::move(callback));
}

base::CallbackListSubscription TabModel::RegisterBlockedStateChanged(
    TabInterface::BlockedStateChangedCallback callback) {
  return blocked_state_changed_callback_list_.Add(std::move(callback));
}

bool TabModel::CanShowModalUI() const {
  return !showing_modal_ui_;
}

std::unique_ptr<ScopedTabModalUI> TabModel::ShowModalUI() {
  return std::make_unique<ScopedTabModalUIImpl>(this);
}

base::CallbackListSubscription TabModel::RegisterModalUIChanged(
    TabInterface::TabInterfaceCallback callback) {
  return modal_ui_changed_callback_list_.Add(std::move(callback));
}

bool TabModel::IsInNormalWindow() const {
  return GetModelForTabInterface()->delegate()->IsNormalWindow();
}

BrowserWindowInterface* TabModel::GetBrowserWindowInterface() {
  if (soon_to_be_owning_model_ || owning_model_) {
    return GetModelForTabInterface()->delegate()->GetBrowserWindowInterface();
  }
  return nullptr;
}

const BrowserWindowInterface* TabModel::GetBrowserWindowInterface() const {
  return const_cast<TabModel*>(this)->GetBrowserWindowInterface();
}

tabs::TabFeatures* TabModel::GetTabFeatures() {
  return tab_features_.get();
}

const tabs::TabFeatures* TabModel::GetTabFeatures() const {
  return tab_features_.get();
}

bool TabModel::IsPinned() const {
  return pinned_;
}

bool TabModel::IsBlocked() const {
  return blocked_;
}

bool TabModel::IsSplit() const {
  return split_.has_value();
}

std::optional<split_tabs::SplitTabId> TabModel::GetSplit() const {
  return split_;
}

void TabModel::SetSplit(std::optional<split_tabs::SplitTabId> split) {
  if (split_ != split) {
    split_ = split;
    split_changed_callback_list_.Notify();
  }
}

std::optional<tab_groups::TabGroupId> TabModel::GetGroup() const {
  return group_;
}

void TabModel::Close() {
  auto* window_interface = GetBrowserWindowInterface();
  auto* tab_strip = window_interface->GetTabStripModel();
  CHECK(tab_strip);
  tab_strip->CloseWebContents(contents_.get(), TabCloseTypes::CLOSE_NONE);
}

void TabModel::DidEnterForeground(base::PassKey<TabStripModel>) {
  magican_rest_timer_.Stop();
  did_enter_foreground_callback_list_.Notify(this);
}

void TabModel::OnVisibilityChanged(content::Visibility visibility) {
  const bool new_visible =
      contents_->GetVisibility() != content::Visibility::HIDDEN;
  const bool became_visible = new_visible && !visible_;
  visible_ = new_visible;
  if (became_visible) {
    did_become_visible_callback_list_.Notify(this);
  }
}

TabModel::PreventFeatureInitializationForTesting::
    PreventFeatureInitializationForTesting()
    : scoped_prevent_initialization_(&g_disable_tab_feature_initialization,
                                     true) {}
TabModel::PreventFeatureInitializationForTesting::
    PreventFeatureInitializationForTesting(
        PreventFeatureInitializationForTesting&&) noexcept = default;
TabModel::PreventFeatureInitializationForTesting&
TabModel::PreventFeatureInitializationForTesting::operator=(
    PreventFeatureInitializationForTesting&&) noexcept = default;
TabModel::PreventFeatureInitializationForTesting::
    ~PreventFeatureInitializationForTesting() = default;

TabStripModel* TabModel::GetModelForTabInterface() const {
  CHECK(soon_to_be_owning_model_ || owning_model_);
  return soon_to_be_owning_model_ ? soon_to_be_owning_model_ : owning_model_;
}

void TabModel::UpdateProperties() {
  bool pinned = false;
  std::optional<tab_groups::TabGroupId> group;
  std::optional<split_tabs::SplitTabId> split;

  TabCollection* ancestor = parent_collection_;
  while (ancestor) {
    switch (ancestor->type()) {
      case TabCollection::Type::PINNED:
        pinned = true;
        break;
      case TabCollection::Type::GROUP:
        group = static_cast<TabGroupTabCollection*>(ancestor)->GetTabGroupId();
        break;
      case TabCollection::Type::SPLIT:
        split = static_cast<SplitTabCollection*>(ancestor)->GetSplitTabId();
        break;
      case TabCollection::Type::TABSTRIP:
      case TabCollection::Type::UNPINNED:
        break;
    }
    ancestor = ancestor->GetParentCollection();
  }
  SetPinned(pinned);
  SetGroup(group);
  SetSplit(split);
}

TabModel::ScopedTabModalUIImpl::ScopedTabModalUIImpl(TabModel* tab)
    : tab_(tab->weak_factory_.GetWeakPtr()) {
  tab_->showing_modal_ui_ = true;
  tab_->modal_ui_changed_callback_list_.Notify(tab_.get());
}

TabModel::ScopedTabModalUIImpl::~ScopedTabModalUIImpl() {
  if (tab_) {
    tab_->showing_modal_ui_ = false;
    tab_->modal_ui_changed_callback_list_.Notify(tab_.get());
  }
}

ui::UnownedUserDataHost& TabModel::GetUnownedUserDataHost() {
  return unowned_user_data_host_;
}
const ui::UnownedUserDataHost& TabModel::GetUnownedUserDataHost() const {
  return unowned_user_data_host_;
}

void TabModel::WriteIntoTrace(perfetto::TracedValue context) const {
  auto dict = std::move(context).WriteDictionary();
  dict.Add("web_contents", GetContents());
  dict.Add("pinned", IsPinned());
  dict.Add("split", IsSplit());
  dict.Add("blocked", IsBlocked());
}

std::unique_ptr<content::WebContents> TabModel::DiscardContents(
    std::unique_ptr<content::WebContents> contents) {
  CHECK_EQ(contents_->GetBrowserContext(), contents->GetBrowserContext());
  CreateSessionServiceTabHelper(contents.get());
  will_discard_contents_callback_list_.Notify(this, contents_, contents.get());
  contents_->RemoveUserData(tabs::TabLookupFromWebContents::UserDataKey());
  std::unique_ptr<content::WebContents> old_contents =
      std::move(contents_owned_);
  contents_owned_ = std::move(contents);
  contents_ = contents_owned_.get();
  WebContentsObserver::Observe(contents_);

  const SessionID session_id = sessions::SessionTabHelper::IdForTab(contents_);
  CHECK(session_id.is_valid());
  SetSessionId(session_id.id());

  tabs::TabLookupFromWebContents::CreateForWebContents(contents_, this);
  return old_contents;
}

// static
std::unique_ptr<content::WebContents> TabModel::DestroyAndTakeWebContents(
    std::unique_ptr<TabModel> tab_model) {
  std::unique_ptr<content::WebContents> contents =
      std::move(tab_model->contents_owned_);
  return contents;
}

void TabModel::DestroyTabFeatures() {
  tab_features_.reset();
}

}  // namespace tabs
