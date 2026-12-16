// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/browser_automation_host.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

#include "base/auto_reset.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/default_tick_clock.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/infobars/simple_alert_infobar_creator.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/group_color.h"
#include "chrome/browser/magican/automation/lane_partition.h"
#include "chrome/browser/magican/automation/rendering_probe.h"
#include "chrome/browser/magican/automation/snapshot_structure.h"
#include "chrome/browser/magican/automation/surface_title.h"
#include "chrome/browser/magican/automation/tab_attachment.h"
#include "chrome/browser/magican/automation/tabless_lanes.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/automation/user_input.h"
#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"
#include "chrome/browser/magican/common/composer_page_viewport.h"
#include "chrome/browser/magican/common/first_drop_note_source.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/magican/signals/page_signals_service.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"
#include "chrome/browser/magican/sync/magican_sync_endpoint.h"
#include "chrome/browser/magican/tabs/tab_management.h"
#include "chrome/browser/magican/wheel/wheel_controller.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/infobars/core/infobar_delegate.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/scoped_accessibility_mode.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_updates_and_events.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crypto/sha2.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "third_party/blink/public/common/frame/user_activation_state.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "ui/base/base_window.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/automation/app_tape_playback.h"
#endif

namespace magican::automation {

namespace {

// Keeping the associated endpoint with the document also releases callbacks
// when the primary document is replaced.
class NativeControlDocument
    : public content::DocumentUserData<NativeControlDocument> {
 public:
  mojo::AssociatedRemote<mojom::NativeControlAgent>& remote() {
    return remote_;
  }

 private:
  friend content::DocumentUserData<NativeControlDocument>;

  explicit NativeControlDocument(content::RenderFrameHost* frame)
      : DocumentUserData(frame) {
    frame->GetRemoteAssociatedInterfaces()->GetInterface(&remote_);
  }

  mojo::AssociatedRemote<mojom::NativeControlAgent> remote_;
  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(NativeControlDocument);

struct NativeInputDocumentPin {
  content::WeakDocumentPtr document;
  int64_t navigation_id;

  content::RenderFrameHost* Resolve() const {
    auto* frame = document.AsRenderFrameHostIfValid();
    return frame && frame->GetNavigationId() == navigation_id ? frame : nullptr;
  }

  AutomationHost::NativeInputCompletion Completion() const {
    using Completion = AutomationHost::NativeInputCompletion;
    const auto* frame = Resolve();
    return frame && frame->IsActive() ? Completion::kDispatched
                                      : Completion::kDispatchedDocumentChanged;
  }
};

using CurrentPaymentFrame =
    base::RepeatingCallback<content::RenderFrameHost*()>;

void ReadPagePaymentObservation(CurrentPaymentFrame current,
                                base::UnguessableToken token,
                                AutomationHost::PagePaymentCommitReply reply) {
  auto* frame = current.Run();
  if (!frame) {
    std::move(reply).Run(std::string("check_site"));
    return;
  }
  auto& remote = NativeControlDocument::GetOrCreateForCurrentDocument(frame)->remote();
  remote->ReadPagePaymentResult(
      token, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                 base::BindPostTaskToCurrentDefault(base::BindOnce(
                     [](CurrentPaymentFrame current,
                        AutomationHost::PagePaymentCommitReply reply,
                        mojom::NativePagePaymentOutcome outcome) {
                       using Outcome = mojom::NativePagePaymentOutcome;
                       if (!current.Run() || outcome == Outcome::kUnknown) {
                         std::move(reply).Run(std::string("check_site"));
                         return;
                       }
                       std::move(reply).Run(std::string(
                           outcome == Outcome::kPageReportedPaid
                               ? "page_reported_paid"
                               : "page_reported_declined"));
                     },
                     std::move(current), std::move(reply))),
                 mojom::NativePagePaymentOutcome::kUnknown));
}

bool IsRoleAllowedForTapeAction(std::string_view action,
                                std::string_view role) {
  constexpr auto kControlRoles = std::to_array<std::string_view>(
      {"button", "link", "checkbox", "radio", "menuitem", "tab", "textbox",
       "combobox"});
  if (action == "pointer_release" || action == "touch" || action == "key") {
    return std::ranges::contains(kControlRoles, role);
  }
  if (action == "type") {
    return role == "textbox" || role == "combobox";
  }
  if (action == "scroll") {
    return role == "region" || role == "document";
  }
  return (action == "navigate" || action == "capture") && role == "document";
}

mojom::NativeControlAction ToMojomAction(
    AutomationHost::NativeControlAction action) {
  switch (action) {
    case AutomationHost::NativeControlAction::kFocus:
      return mojom::NativeControlAction::kFocus;
    case AutomationHost::NativeControlAction::kActivate:
      return mojom::NativeControlAction::kActivate;
    case AutomationHost::NativeControlAction::kEdit:
      return mojom::NativeControlAction::kEdit;
  }
  NOTREACHED();
}

void DispatchNativeControl(base::WeakPtr<BrowserAutomationHost> host,
                           BrowserAutomationHost::NativeWheelInput wheel,
                           const std::string& lane,
                           TabKey tab,
                           NativeInputDocumentPin document,
                           mojom::NativeControlTargetPtr target,
                           mojom::NativeControlAction action,
                           std::string text,
                           base::TimeTicks deadline,
                           std::optional<int64_t> tape_receipt,
                           AutomationHost::NativeInputReply reply) {
  using Error = AutomationHost::NativeInputError;
  using Completion = AutomationHost::NativeInputCompletion;
  using Dispatch = mojom::NativeControlDispatch;
  auto* frame = document.Resolve();
  if (!host) {
    std::move(reply).Run(base::unexpected(Error::kTargetChanged));
    return;
  }
  if (host->IsPagePaymentBlocked(tab)) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }
  if (auto error = host->NativeInputTargetError(lane, tab, frame)) {
    std::move(reply).Run(base::unexpected(*error));
    return;
  }
  if (base::TimeTicks::Now() >= deadline) {
    std::move(reply).Run(base::unexpected(Error::kTargetChanged));
    return;
  }
  auto* channel = NativeControlDocument::GetForCurrentDocument(frame);
  if (!channel || !channel->remote().is_connected()) {
    std::move(reply).Run(base::unexpected(Error::kTargetChanged));
    return;
  }
  // This is the final browser-side check for the direct renderer operation.
  if (host->ResolveNativeWheelInput(wheel) != frame) {
    std::move(reply).Run(base::unexpected(Error::kWheelHeld));
    return;
  }
  const int bottom_inset = host->ComposerBottomInset(tab);
  const bool describe_for_tape = tape_receipt.has_value();
  auto on_dispatch = base::BindOnce(
      [](base::WeakPtr<BrowserAutomationHost> host,
         BrowserAutomationHost::NativeWheelInput wheel, const std::string& lane,
         TabKey tab, NativeInputDocumentPin document,
         mojom::NativeControlAction action, std::optional<int64_t> tape_receipt,
         AutomationHost::NativeInputReply reply, Dispatch outcome,
         std::optional<std::string> button_name,
         std::optional<std::string> tape_role) {
        DVLOG(1) << "Magican native control " << static_cast<int>(action)
                 << " outcome: " << static_cast<int>(outcome);
        switch (outcome) {
          case Dispatch::kRejected:
            std::move(reply).Run(base::unexpected(Error::kTargetChanged));
            return;
          case Dispatch::kDispatched: {
            const auto completion = document.Completion();
            if (host && tape_receipt && completion == Completion::kDispatched) {
              auto current = base::BindRepeating(
                  [](base::WeakPtr<BrowserAutomationHost> host,
                     const BrowserAutomationHost::NativeWheelInput& wheel,
                     const NativeInputDocumentPin& document) {
                    auto* frame = document.Resolve();
                    return host && frame &&
                           host->ResolveNativeWheelInput(wheel) == frame;
                  },
                  host, wheel, document);
              if (button_name && button_name->size() > 640) {
                button_name.reset();
              }
              if (tape_role &&
                  (*tape_role == "textbox" || *tape_role == "combobox")) {
                host->registry().NoteTapeWitness(
                    lane, tab, *tape_receipt, *tape_role, std::nullopt,
                    std::move(current));
              } else {
                host->registry().NoteTapeButton(lane, tab, *tape_receipt,
                                                std::move(button_name),
                                                std::move(current));
              }
            }
            std::move(reply).Run(completion);
            return;
          }
          case Dispatch::kUnconfirmed:
            std::move(reply).Run(Completion::kUnconfirmed);
            return;
        }
      },
      host, wheel, lane, tab, std::move(document), action,
      describe_for_tape ? tape_receipt : std::nullopt, std::move(reply));
  channel->remote()->Dispatch(
      std::move(target), action, text, deadline, bottom_inset,
      describe_for_tape,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindPostTaskToCurrentDefault(std::move(on_dispatch)),
          Dispatch::kUnconfirmed, std::optional<std::string>(),
          std::optional<std::string>()));
}

InputSource SourceOfInput(const blink::WebInputEvent& event) {
  const int modifiers = event.GetModifiers();
  if (modifiers & blink::WebInputEvent::kFromMagican) {
    return InputSource::kNativeMagican;
  }
  if (modifiers & blink::WebInputEvent::kFromDebugger) {
    return InputSource::kDebugger;
  }
  return InputSource::kUser;
}

// The periodic in-window check (background.js:867), and how long the first
// probe after an attach waits for the session's focus emulation.
constexpr base::TimeDelta kRecheckInterval = base::Seconds(30);
constexpr base::TimeDelta kFirstProbeDelay = base::Seconds(1);
constexpr base::TimeDelta kLatePopupWindow = base::Seconds(60);

bool LatePopupCleanupEnabled() {
  return magican::menus::IsNativeAutomationEnabled() &&
         base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3);
}

bool FromPrimaryPage(content::WebContents* contents,
                     content::RenderFrameHost* source) {
  return source && source->GetMainFrame() == contents->GetPrimaryMainFrame();
}

// A window of its own is this size (automation_surface.js:25).
constexpr int kOwnWindowWidth = 1280;
constexpr int kOwnWindowHeight = 800;

// ⏸ while the run waits for the owner, ✓ when it is done; failure clears the
// mark (extension_messages.js:392-406).
GroupMark MarkFor(const LaneStatus* status) {
  if (!status) {
    return GroupMark::kNone;
  }
  switch (status->status) {
    case LaneRunStatus::kPaused:
    case LaneRunStatus::kWaitingUser:
      return GroupMark::kWaiting;
    case LaneRunStatus::kSucceeded:
      return GroupMark::kDone;
    case LaneRunStatus::kRunning:
    case LaneRunStatus::kWaitingChildren:
    case LaneRunStatus::kFailed:
      return GroupMark::kNone;
  }
  NOTREACHED();
}

void EnsurePinnedMagicanHome(BrowserWindowInterface& window) {
  if (window.GetType() != BrowserWindowInterface::Type::TYPE_NORMAL ||
      !window.GetProfile()->IsRegularProfile()) {
    return;
  }
  auto* strip = window.GetTabStripModel();
  const GURL home(std::string(chrome::kPackagedMagicanUiOrigin) + "/home");
  for (auto* tab : *strip) {
    if (!tab->IsPinned()) {
      break;
    }
    if (tab->GetContents()->GetVisibleURL() == home) {
      return;
    }
  }
  NavigateParams params(&window, home, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kNewBackgroundTab;
  params.tabstrip_index = 0;
  params.tabstrip_add_types =
      AddTabTypes::ADD_PINNED | AddTabTypes::ADD_FORCE_INDEX;
  Navigate(&params);
}

// The window `contents` is a tab of, and its index there.
std::optional<std::pair<BrowserWindowInterface*, int>> PlaceOf(
    content::WebContents* contents) {
  tabs::TabInterface* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window) {
    return std::nullopt;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) {
    return std::nullopt;
  }
  return std::make_pair(window, index);
}

}  // namespace

// A native opener and its recorded descendants share the original deadline
// and user veto. This object confers no lane ownership.
class BrowserAutomationHost::PopupLineage
    : public base::RefCounted<BrowserAutomationHost::PopupLineage> {
 public:
  PopupLineage(const std::string& lane, content::RenderFrameHost& opener)
      : lane(lane), opener_document(opener.GetWeakDocumentPtr()) {}

  bool OpenForCleanup(base::TimeTicks now) const {
    return !vetoed && !deadline.is_null() && now < deadline;
  }

  const std::string lane;
  const content::WeakDocumentPtr opener_document;
  base::TimeTicks deadline;
  std::optional<tab_groups::TabGroupId> lane_group;
  bool vetoed = false;

 private:
  friend class base::RefCounted<PopupLineage>;
  ~PopupLineage() = default;
};

// Watches one owned tab's WebContents.
class BrowserAutomationHost::TabWatcher : public content::WebContentsObserver {
 public:
  TabWatcher(BrowserAutomationHost* owner,
             TabKey tab,
             content::WebContents* contents)
      : content::WebContentsObserver(contents), owner_(owner), tab_(tab) {
    if (owner_->wheel_controller_) {
      if (tabs::TabInterface* live_tab = tabs::TabHandle(tab_).Get()) {
        will_discard_ =
            live_tab->RegisterWillDiscardContents(base::BindRepeating(
                &TabWatcher::WillDiscardContents, base::Unretained(this)));
        will_detach_ = live_tab->RegisterWillDetach(base::BindRepeating(
            &TabWatcher::WillDetach, base::Unretained(this)));
      }
    }
    // X1 C-2 R2: a lane-slot tab's contents swap is judged at the swap, not
    // on the posted replacement check, so no request can reach the
    // replacement under the lane's authority in between.
    if (owner_->tabless_) {
      if (tabs::TabInterface* live_tab = tabs::TabHandle(tab_).Get()) {
        lane_will_discard_ =
            live_tab->RegisterWillDiscardContents(base::BindRepeating(
                &TabWatcher::LaneWillDiscardContents, base::Unretained(this)));
      }
    }
  }

  // O3: every tab an owned page opens joins its lane, as the extension's
  // webNavigation.onCreatedNavigationTarget ledger did (tabs.js:49-61),
  // noopener popups included.
  void DidOpenRequestedURL(content::WebContents* new_contents,
                           content::RenderFrameHost* source_render_frame_host,
                           const GURL& url,
                           const content::Referrer& referrer,
                           WindowOpenDisposition disposition,
                           ui::PageTransition transition,
                           bool started_from_context_menu,
                           bool renderer_initiated) override {
    // Only the page opens popups for the lane. "Open link in new tab" and
    // other browser-initiated openings are the user's: the context menu
    // calls WebContents::OpenURL browser-initiated with the context-menu
    // flag (render_view_context_menu.cc:3940-3964).
    if (started_from_context_menu || !renderer_initiated) {
      return;
    }
    // A tab-less target's popups arrive through its delegate
    // (TablessLaneStore::AddNewContents), which claims them for the lane.
    if (tabless::IsTablessKey(tab_)) {
      return;
    }
    // SD7: so is a page the user's own gesture opened, a middle- or
    // Cmd-click included: their latest input reached the tab without
    // DevTools' kFromDebugger marker, within the activation lifespan.
    if (OpenedByUser(interaction_, base::TimeTicks::Now(),
                     blink::kActivationLifespan)) {
      return;
    }
    owner_->OnPopupOpened(tab_, source_render_frame_host, new_contents);
  }

  // SD7: the user's own activating input on the tab. Scroll starts do not
  // count (see user_input.h); Chrome's own actor clicks
  // (click_tool_request.cc) carry no debugger marker and count as the
  // user's, which is right: they are not the lane's.
  void DidGetUserInteraction(const blink::WebInputEvent& event) override {
    const bool user_activation = RecordInteraction(
        interaction_,
        event.GetType() != blink::WebInputEvent::Type::kGestureScrollBegin,
        SourceOfInput(event), base::TimeTicks::Now());
    if (SourceOfInput(event) == InputSource::kUser) {
      VetoCleanup();
    }
    if (!user_activation || !owner_->wheel_controller_ ||
        replacement_pending_) {
      return;
    }
    tabs::TabInterface* tab = tabs::TabHandle(tab_).Get();
    BrowserWindowInterface* window =
        tab ? tab->GetBrowserWindowInterface() : nullptr;
    if (window && window->IsActive() && tab->IsVisible() &&
        tab->GetContents() == web_contents()) {
      const bool click_follows =
          SourceOfInput(event) == InputSource::kUser &&
          (event.GetType() == blink::WebInputEvent::Type::kMouseDown ||
           event.GetType() == blink::WebInputEvent::Type::kTouchStart);
      const bool user_input_took_wheel =
          owner_->wheel_controller_->TakeWheelOnUserInput(tab_, click_follows);
      if (click_follows) {
        owner_->wheel_controller_->NotifyLessonUserClick(
            tab_, base::TimeTicks::Now(), user_input_took_wheel);
      }
    }
  }

  void BeforeUnloadDialogCancelled() override { VetoCleanup(); }

  // SD7: the latest activating input on the tab was the user's, within the
  // activation lifespan (review I3).
  bool LatestInputWasUser() const {
    return OpenedByUser(interaction_, base::TimeTicks::Now(),
                        blink::kActivationLifespan);
  }

  void VetoCleanup() {
    user_touched_ = true;
    if (lineage_) {
      lineage_->vetoed = true;
    }
  }

  const scoped_refptr<PopupLineage>& lineage() const { return lineage_; }
  bool user_touched() const { return user_touched_; }

  scoped_refptr<PopupLineage> LineageFor(const std::string& lane) {
    auto* frame = web_contents()->GetPrimaryMainFrame();
    if (!frame || user_touched_) {
      return nullptr;
    }
    if (lineage_ &&
        (lineage_->lane != lane ||
         lineage_->opener_document.AsRenderFrameHostIfValid() != frame)) {
      lineage_->vetoed = true;
      lineage_.reset();
    }
    if (!lineage_) {
      lineage_ = base::MakeRefCounted<PopupLineage>(lane, *frame);
    }
    return lineage_;
  }

  void ForgetLineage(const std::string& lane) {
    if (lineage_ && lineage_->lane == lane) {
      lineage_->vetoed = true;
      lineage_.reset();
    }
  }

  void ExpireLineage(base::TimeTicks now) {
    if (lineage_ && !lineage_->deadline.is_null() &&
        now >= lineage_->deadline) {
      lineage_.reset();
    }
  }

  // Observe only during an active decision window. Never copy the tree,
  // retain content, generate a token per mutation, or push events to clients.
  std::optional<std::string> LiveRevision(uint64_t grant, uint64_t wheel) {
    if (!live_mode_) {
      live_mode_ = content::BrowserAccessibilityState::GetInstance()
                       ->CreateScopedModeForWebContents(
                           web_contents(),
                           ui::kAXModeBasic | ui::AXMode::kExtendedProperties);
    }
    if (!live_mode_) {
      return std::nullopt;
    }
    live_idle_.Start(FROM_HERE, base::Seconds(30), this, &TabWatcher::StopLive);
    auto* frame = web_contents()->GetPrimaryMainFrame();
    const auto* root = web_contents()->GetAccessibilityRootNode();
    const auto* tree = root ? root->tree() : nullptr;
    if (!frame || web_contents()->GetController().GetPendingEntry()) {
      live_revision_.clear();
      return std::nullopt;
    }
    if (!tree || tree->GetTreeUpdateInProgressState() ||
        tree->GetAXTreeID() != frame->GetAXTreeID()) {
      live_revision_.clear();
      return std::string();  // Authorized, but AX is still warming.
    }
    if (live_revision_.empty() || live_grant_ != grant || live_wheel_ != wheel) {
      live_grant_ = grant;
      live_wheel_ = wheel;
      live_revision_ = base::UnguessableToken::Create().ToString();
    }
    if (live_document_.empty()) {
      live_document_ = base::UnguessableToken::Create().ToString();
    }
    return live_revision_;
  }

  const std::string& LiveDocument() const { return live_document_; }

  void StopLive() {
    live_document_.clear();
    live_idle_.Stop();
    live_revision_.clear();
    live_mode_.reset();
  }

  void AccessibilityEventReceived(const ui::AXUpdatesAndEvents& bundle) override {
    if (!bundle.updates.empty()) {
      live_revision_.clear();
    }
  }
  void AccessibilityLocationChangesReceived(
      const ui::AXTreeID&, ui::AXLocationAndScrollUpdates&) override {
    live_revision_.clear();
  }
  void AXTreeIDForMainFrameHasChanged() override { live_revision_.clear(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      StopLive();
    }
  }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    StopLive();
  }
  void DidStartNavigation(content::NavigationHandle* handle) override {
    live_document_.clear();
    live_revision_.clear();
    if (handle->IsInPrimaryMainFrame()) {
      owner_->OnPrimaryNavigationStarted(tab_, handle->GetNavigationId(),
                                         handle->GetDevToolsNavigationToken());
    }
  }

  // Cookie scope B2: every document a frame of the tab commits, main frame
  // and iframes alike, as content's own Network.getCookies counts every
  // frame's URL.
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    live_document_.clear();
    live_revision_.clear();
    if (handle->IsInPrimaryMainFrame()) {
      owner_->OnPrimaryNavigationCommitted(
          tab_, handle->GetNavigationId(),
          handle->HasCommitted() && !handle->IsErrorPage(),
          handle->GetDevToolsNavigationToken());
    }
    if (handle->HasCommitted() && !handle->IsErrorPage()) {
      owner_->OnNavigationCommitted(tab_, handle->GetURL());
    }
  }

  void PrimaryPageChanged(content::Page& page) override {
    live_document_.clear();
    live_revision_.clear();
    if (owner_->wheel_controller_ && !replacement_pending_) {
      owner_->wheel_controller_->TabDocumentChanged(tab_);
    }
  }

  bool replacement_pending() const { return replacement_pending_; }

  void WebContentsDestroyed() override {
    // Deletes `this`.
    owner_->OnContentsDestroyed(tab_, replacement_pending_);
  }

 private:
  std::unique_ptr<content::ScopedAccessibilityMode> live_mode_;
  base::OneShotTimer live_idle_;
  std::string live_document_;
  std::string live_revision_;
  uint64_t live_grant_ = 0;
  uint64_t live_wheel_ = 0;

  void WillDiscardContents(tabs::TabInterface* tab,
                           content::WebContents* old_contents,
                           content::WebContents* new_contents) {
    // Fence the old page now. Rebind through the existing replacement path
    // after TabModel installs the new contents, even if the old ones are kept.
    if (!replacement_pending_) {
      replacement_pending_ = true;
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostNonNestableTask(
          FROM_HERE,
          base::BindOnce(&BrowserAutomationHost::CheckTabAfterContentsDestroyed,
                         owner_->weak_factory_.GetWeakPtr(), tab_));
    }
    owner_->wheel_controller_->TabDocumentChanged(tab_,
                                                  /*replaced_contents=*/true);
  }

  void LaneWillDiscardContents(tabs::TabInterface* tab,
                               content::WebContents* old_contents,
                               content::WebContents* new_contents) {
    owner_->OnLaneTabContentsReplacing(tab_, new_contents);
  }

  void WillDetach(tabs::TabInterface* tab,
                  tabs::TabInterface::DetachReason reason) {
    if (reason == tabs::TabInterface::DetachReason::kDelete) {
      owner_->wheel_controller_->TabClosed(tab_);
    }
  }

  const raw_ptr<BrowserAutomationHost> owner_;
  const TabKey tab_;
  bool replacement_pending_ = false;
  base::CallbackListSubscription will_discard_;
  base::CallbackListSubscription lane_will_discard_;
  base::CallbackListSubscription will_detach_;
  TabInteraction interaction_;
  bool user_touched_ = false;
  scoped_refptr<PopupLineage> lineage_;
};

// Watches a popup that window.open created before it had a tab:
// WebContentsImpl::CreateNewWindow notifies DidOpenRequestedURL while the
// new contents is still pending, before the browser inserts it into a tab
// strip (content/browser/web_contents/web_contents_impl.cc:5925-5944).
class BrowserAutomationHost::PendingPopupWatcher
    : public content::WebContentsObserver {
 public:
  PendingPopupWatcher(BrowserAutomationHost* owner,
                      TabKey opener,
                      std::optional<TabKey> owner_tab,
                      content::WebContents* contents,
                      std::string lane,
                      scoped_refptr<PopupLineage> lineage,
                      uint64_t observed_sequence,
                      std::string opener_target_id,
                      bool late_only = false)
      : content::WebContentsObserver(contents),
        owner_(owner),
        opener_(opener),
        owner_tab_(owner_tab),
        observed_sequence_(observed_sequence),
        opener_target_id_(std::move(opener_target_id)),
        lane_(std::move(lane)),
        lineage_(std::move(lineage)),
        late_only_(late_only) {}

  TabKey opener() const { return opener_; }
  // The owner's active tab when the popup was opened, before it took focus.
  std::optional<TabKey> owner_tab() const { return owner_tab_; }
  // The sequence burned when window.open was observed, before the tab
  // existed. Claim uses it so a later hello cannot adopt this popup.
  uint64_t observed_sequence() const { return observed_sequence_; }
  const std::string& opener_target_id() const { return opener_target_id_; }
  const std::string& lane() const { return lane_; }
  const scoped_refptr<PopupLineage>& lineage() const { return lineage_; }
  bool late_only() const { return late_only_; }
  bool user_touched() const { return user_touched_; }

  void VetoCleanup() {
    user_touched_ = true;
    if (lineage_) {
      lineage_->vetoed = true;
    }
  }

  void RememberInsertionGroup(std::optional<tab_groups::TabGroupId> group) {
    if (!inserted_) {
      inserted_ = true;
      insertion_group_ = group;
    }
  }

  void VetoChangedGroup(std::optional<tab_groups::TabGroupId> group) {
    if (inserted_ && group != insertion_group_) {
      // Group placement alone vetoes this tab. It does not establish user
      // interaction with the opener or its other descendants.
      user_touched_ = true;
    }
  }

  bool TakeCloseTask() { return !std::exchange(close_task_posted_, true); }

  bool IsStableGroup(std::optional<tab_groups::TabGroupId> group) const {
    return inserted_ && !user_touched_ && group == insertion_group_ &&
           (!group || group == lineage_->lane_group);
  }

  void DidOpenRequestedURL(content::WebContents* popup,
                           content::RenderFrameHost* source,
                           const GURL& url,
                           const content::Referrer& referrer,
                           WindowOpenDisposition disposition,
                           ui::PageTransition transition,
                           bool started_from_context_menu,
                           bool renderer_initiated) override {
    if (lineage_ && !lineage_->vetoed && renderer_initiated &&
        !started_from_context_menu && FromPrimaryPage(web_contents(), source)) {
      owner_->TrackNestedPopup(*this, popup);
    }
  }

  void DidGetUserInteraction(const blink::WebInputEvent& event) override {
    if (!lane_.empty() && SourceOfInput(event) == InputSource::kUser) {
      VetoCleanup();
    }
  }

  void BeforeUnloadDialogCancelled() override { VetoCleanup(); }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (lineage_ && handle->IsInPrimaryMainFrame() &&
        (handle->GetPageTransition() & ui::PAGE_TRANSITION_FROM_ADDRESS_BAR)) {
      VetoCleanup();
    }
    // May delete `this`.
    owner_->TryClaimPendingPopup(web_contents());
  }
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    // May delete `this`.
    owner_->TryClaimPendingPopup(web_contents());
  }
  void WebContentsDestroyed() override {
    // Deletes `this`.
    owner_->ForgetPendingPopup(web_contents());
  }

 private:
  const raw_ptr<BrowserAutomationHost> owner_;
  const TabKey opener_;
  const std::optional<TabKey> owner_tab_;
  const uint64_t observed_sequence_;
  const std::string opener_target_id_;
  const std::string lane_;
  const scoped_refptr<PopupLineage> lineage_;
  const bool late_only_;
  std::optional<tab_groups::TabGroupId> insertion_group_;
  bool inserted_ = false;
  bool close_task_posted_ = false;
  bool user_touched_ = false;
};

BrowserAutomationHost::BrowserAutomationHost()
    : BrowserAutomationHost(Driver::kSession) {}

BrowserAutomationHost::BrowserAutomationHost(Driver driver)
    : AutomationHost(driver),
      popup_clock_(base::DefaultTickClock::GetInstance()) {
  // The host is created after the browser starts (PostBrowserStart), when
  // the startup profile is loaded: pin it now, not whenever a client first
  // asks. Explicit selection is a C1 decision (see the status file).
  AutomationProfile();
  registry_.observers().AddStatusObserver(this);
  no_ai_tab_subscription_ = magican::ObserveNoAiTabChanges(base::BindRepeating(
      &BrowserAutomationHost::OnNoAiTabChanged, weak_factory_.GetWeakPtr()));
  magican::menus::SetAutomationLink(this);
  if (LatePopupCleanupEnabled()) {
    popup_tab_tracker_.emplace(this, this);
    popup_tab_tracker_->Init();
  }
  // Contract v1.3: tab-less lanes, behind their own feature (on by default
  // on macOS, tabless_policy.cc).
  if (base::FeatureList::IsEnabled(tabless::kMagicanTablessLanes)) {
    tabless_ = std::make_unique<TablessLaneStore>(this);
    // A WeakPtr receiver cannot return a value: the host is an argument.
    SetLaneUserInputQuery(base::BindRepeating(
        [](base::WeakPtr<BrowserAutomationHost> host,
           content::WebContents* initiator) {
          return host && host->LatestInputWasUser(initiator);
        },
        weak_factory_.GetWeakPtr()));
  }
}

BrowserAutomationHost::~BrowserAutomationHost() {
  // Offscreen contents go first, while everything that watches them is
  // still here.
  if (tabless_) {
    SetLaneUserInputQuery(LaneUserInputQuery());
  }
  tabless_.reset();
  if (wheel_controller_) {
    wheel_controller_->ClearTabs();
    wheel::SetWheelStateProvider(nullptr);
  }
  registry_.observers().RemoveStatusObserver(this);
  if (magican::menus::GetAutomationLink() == this) {
    magican::menus::SetAutomationLink(nullptr);
  }
}

void BrowserAutomationHost::StartWheel() {
  wheel_controller_ = std::make_unique<wheel::WheelController>(
      registry_,
      base::BindRepeating(&BrowserAutomationHost::SendExecutionControl,
                          base::Unretained(this), /*from_wheel=*/true),
      base::BindRepeating(&BrowserAutomationHost::FindWheelHandoffTab,
                          base::Unretained(this)),
      base::BindRepeating(&BrowserAutomationHost::SendPeerGrantRelease,
                          base::Unretained(this)));
  wheel_controller_->SetLessonClickCallback(base::BindRepeating(
      &BrowserAutomationHost::RecordLessonClick, base::Unretained(this)));
  wheel::SetWheelStateProvider(wheel_controller_.get());
}

BrowserAutomationHost::NativeWheelInput::NativeWheelInput(
    base::WeakPtr<BrowserAutomationHost> host,
    std::string lane,
    TabKey tab,
    content::WeakDocumentPtr document,
    uint64_t revision)
    : host_(std::move(host)),
      lane_(std::move(lane)),
      tab_(tab),
      document_(std::move(document)),
      revision_(revision) {}

BrowserAutomationHost::NativeWheelInput::NativeWheelInput(
    const NativeWheelInput&) = default;
BrowserAutomationHost::NativeWheelInput&
BrowserAutomationHost::NativeWheelInput::operator=(const NativeWheelInput&) =
    default;
BrowserAutomationHost::NativeWheelInput::~NativeWheelInput() = default;

std::optional<BrowserAutomationHost::NativeWheelInput>
BrowserAutomationHost::PinNativeWheelInput(const std::string& lane,
                                           TabKey tab,
                                           content::RenderFrameHost& frame) {
  const auto revision = NativeWheelRevision(lane, tab, frame);
  if (!revision) {
    return std::nullopt;
  }
  return NativeWheelInput(weak_factory_.GetWeakPtr(), lane, tab,
                          frame.GetWeakDocumentPtr(), *revision);
}

content::RenderFrameHost* BrowserAutomationHost::ResolveNativeWheelInput(
    const NativeWheelInput& input) const {
  if (input.host_.get() != this) {
    return nullptr;
  }
  auto* frame = input.document_.AsRenderFrameHostIfValid();
  return frame && NativeWheelRevision(input.lane_, input.tab_, *frame) ==
                      input.revision_
             ? frame
             : nullptr;
}

content::RenderWidgetHost* BrowserAutomationHost::AuthorizeNativeWheelEvent(
    const NativeWheelInput& input,
    blink::WebInputEvent& event) const {
  auto* frame = ResolveNativeWheelInput(input);
  auto* widget = frame ? frame->GetRenderWidgetHost() : nullptr;
  if (widget) {
    event.SetModifiers(event.GetModifiers() |
                       blink::WebInputEvent::kFromMagican);
  }
  return widget;
}

bool BrowserAutomationHost::HasNativeScroll() const {
  return accepts_sessions() && !!wheel_controller_;
}

AutomationHost::PreparedNativeScroll BrowserAutomationHost::PrepareNativeScroll(
    const std::string& lane,
    TabKey tab) {
  using Error = NativeInputError;
  if (!accepts_sessions()) {
    return base::unexpected(Error::kUnavailable);
  }
  auto* contents = ContentsFor(tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (auto error = NativeInputTargetError(lane, tab, frame)) {
    return base::unexpected(*error);
  }
  auto input = PinNativeWheelInput(lane, tab, *frame);
  if (!input) {
    return base::unexpected(Error::kWheelHeld);
  }
  return base::BindOnce(
      [](base::WeakPtr<BrowserAutomationHost> host, NativeWheelInput input,
         const std::string& lane, TabKey tab, NativeInputDocumentPin document,
         int delta_x, int delta_y, NativeInputReply reply) {
        auto* frame = document.Resolve();
        if (!host) {
          std::move(reply).Run(base::unexpected(Error::kTargetChanged));
          return;
        }
        if (auto error = host->NativeInputTargetError(lane, tab, frame)) {
          std::move(reply).Run(base::unexpected(*error));
          return;
        }
        // Scroll the pinned primary document. A hit-tested wheel event could
        // cross into an iframe or an unrelated scroll container.
        auto script = base::ASCIIToUTF16(base::StrCat(
            {"window.scrollBy({left:", base::NumberToString(delta_x),
             ",top:", base::NumberToString(delta_y), "}); true;"}));
        if (host->ResolveNativeWheelInput(input) != frame) {
          std::move(reply).Run(base::unexpected(Error::kWheelHeld));
          return;
        }
        auto done = base::BindOnce(
            [](NativeInputDocumentPin document, NativeInputReply reply,
               base::Value acknowledged) {
              std::move(reply).Run(acknowledged.is_bool() &&
                                           acknowledged.GetBool()
                                       ? document.Completion()
                                       : NativeInputCompletion::kUnconfirmed);
            },
            std::move(document), std::move(reply));
        frame->ExecuteJavaScriptInIsolatedWorld(
            script, std::move(done), ISOLATED_WORLD_ID_CHROME_INTERNAL);
      },
      weak_factory_.GetWeakPtr(), *input, lane, tab,
      NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                             frame->GetNavigationId()});
}

bool BrowserAutomationHost::HasNativeControls() const {
  return accepts_sessions() && wheel_controller_ &&
         base::TimeTicks::IsConsistentAcrossProcesses();
}

void BrowserAutomationHost::PreparePagePayment(const std::string& lane,
                                               const std::string& execution_id,
                                               const std::string& payment_ref,
                                               const std::string& selector,
                                               PagePaymentReply reply) {
  using Error = NativeInputError;
  const auto* status = registry_.observers().GetStatus(lane);
  const auto bound = registry_.BoundTab(lane);
  if (!BUILDFLAG(IS_MAC) || !HasNativeControls() || !status ||
      status->status != LaneRunStatus::kRunning ||
      status->execution_id != execution_id || !bound ||
      !registry_.RunIsOpen(lane) || !registry_.IsOwned(lane, *bound) ||
      registry_.GetControl(*bound) != Control::kAgent ||
      !IsTabVisible(*bound) || IsTabPrivate(*bound)) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }
  if (const auto blocked = page_payment_blocked_tabs_.find(*bound);
      blocked != page_payment_blocked_tabs_.end()) {
    if (base::TimeTicks::Now() < blocked->second.expiry) {
      std::move(reply).Run(base::unexpected(Error::kUnavailable));
      return;
    }
    page_payment_blocked_tabs_.erase(blocked);
  }
  auto* contents = ContentsFor(*bound);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  auto* tab = tabs::TabHandle(*bound).Get();
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  if (!frame || !frame->IsActive() || !frame->IsRenderFrameLive() ||
      !contents || contents->GetBrowserContext() != profile_ || !tab ||
      !tab->IsActivated() || !window || !window->IsActive() ||
      !frame->GetLastCommittedURL().SchemeIs("https") ||
      IsMagicianUiUrl(frame->GetLastCommittedURL(), ui_origin) ||
      IsMagicianUiUrl(contents->GetVisibleURL(), ui_origin) ||
      magican::HasNoAiSiteRule(contents) ||
      NativeInputTargetError(lane, *bound, frame).has_value() ||
      !PinNativeWheelInput(lane, *bound, *frame)) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }
  page_payment_blocked_tabs_[*bound] = PagePaymentBlock{
      .payment_ref = payment_ref,
      .expiry = base::TimeTicks::Now() + base::Minutes(5),
  };
  auto& remote =
      NativeControlDocument::GetOrCreateForCurrentDocument(frame)->remote();
  if (!remote.is_connected()) {
    ClearPagePaymentBlockIfOwned(*bound, payment_ref);
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }

  const NativeInputDocumentPin document{frame->GetWeakDocumentPtr(),
                                        frame->GetNavigationId()};
  remote->PreparePagePayment(
      selector,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindPostTaskToCurrentDefault(base::BindOnce(
              [](base::WeakPtr<BrowserAutomationHost> host, std::string lane,
                 std::string execution_id, std::string payment_ref,
                 std::string selector, TabKey tab,
                 NativeInputDocumentPin document, PagePaymentReply reply,
                 mojom::NativeControlTargetPtr target,
                 mojom::NativePagePaymentTermsPtr terms) {
                using Error = AutomationHost::NativeInputError;
                auto* frame = document.Resolve();
                const auto* status =
                    host ? host->registry_.observers().GetStatus(lane)
                         : nullptr;
                auto* contents =
                    frame ? content::WebContents::FromRenderFrameHost(frame)
                          : nullptr;
                const GURL ui_origin = chrome::GetMagicanUiOrigin();
                if (!host) {
                  std::move(reply).Run(base::unexpected(Error::kTargetChanged));
                  return;
                }
                const auto block = host->page_payment_blocked_tabs_.find(tab);
                if (!host->HasNativeControls() ||
                    block == host->page_payment_blocked_tabs_.end() ||
                    block->second.payment_ref != payment_ref || !frame ||
                    !contents || !target || !terms || !status ||
                    status->status != LaneRunStatus::kRunning ||
                    status->execution_id != execution_id ||
                    host->registry_.BoundTab(lane) != tab ||
                    !host->registry_.IsOwned(lane, tab) ||
                    host->registry_.GetControl(tab) != Control::kAgent ||
                    contents->GetBrowserContext() != host->profile_.get() ||
                    !host->IsTabVisible(tab) || host->IsTabPrivate(tab) ||
                    contents->GetPrimaryMainFrame() != frame ||
                    !frame->IsActive() || magican::HasNoAiSiteRule(contents) ||
                    !frame->GetLastCommittedURL().SchemeIs("https") ||
                    IsMagicianUiUrl(frame->GetLastCommittedURL(), ui_origin) ||
                    host->NativeInputTargetError(lane, tab, frame)
                        .has_value() ||
                    target->node_id <= 0 || target->observed ||
                    terms->payee.empty() || terms->payee.size() > 160 ||
                    terms->currency.size() != 3 ||
                    terms->amount_minor.empty() ||
                    terms->amount_minor.size() > 20 || terms->scale < 0 ||
                    terms->scale > 4 || terms->payable_id.empty() ||
                    terms->payable_id.size() > 256 ||
                    !base::IsStringASCII(terms->payable_id) ||
                    terms->action_name.empty() ||
                    terms->action_name.size() > 160) {
                  if (host) {
                    host->ClearPagePaymentBlockIfOwned(tab, payment_ref);
                  }
                  std::move(reply).Run(base::unexpected(Error::kTargetChanged));
                  return;
                }
                const GURL& url = frame->GetLastCommittedURL();
                const std::string origin = url::Origin::Create(url).Serialize();
                const std::string document_revision =
                    base::NumberToString(frame->GetNavigationId());
                const std::string action_revision =
                    base::ToLowerASCII(base::HexEncode(crypto::SHA256HashString(
                        base::StrCat({selector, "\n", terms->action_name}))));
                const std::string payment_key =
                    base::ToLowerASCII(base::HexEncode(crypto::SHA256HashString(
                        base::StrCat({origin, "\n", terms->payable_id}))));
                std::erase_if(
                    host->prepared_page_payments_, [](const auto& item) {
                      return base::TimeTicks::Now() >= item.second.expiry;
                    });
                if (host->prepared_page_payments_.size() >= 32) {
                  host->ClearPagePaymentBlockIfOwned(tab, payment_ref);
                  std::move(reply).Run(base::unexpected(Error::kUnavailable));
                  return;
                }
                const std::string payee = terms->payee;
                const std::string currency = terms->currency;
                const std::string amount_minor = terms->amount_minor;
                const int scale = terms->scale;
                host->prepared_page_payments_.insert_or_assign(
                    payment_ref,
                    PreparedPagePayment{
                        .lane = lane,
                        .execution_id = execution_id,
                        .tab = tab,
                        .document = frame->GetWeakDocumentPtr(),
                        .navigation_id = frame->GetNavigationId(),
                        .origin = origin,
                        .payment_ref = payment_ref,
                        .document_revision = document_revision,
                        .action_revision = action_revision,
                        .payment_key = payment_key,
                        .expiry = base::TimeTicks::Now() + base::Minutes(5),
                        .target = std::move(target),
                        .terms = std::move(terms),
                    });
                host->page_payment_blocked_tabs_[tab] =
                    PagePaymentBlock{
                        .payment_ref = payment_ref,
                        .expiry = base::TimeTicks::Now() + base::Minutes(5),
                    };
                base::DictValue response;
                response.Set("lane", lane);
                response.Set("executionId", execution_id);
                response.Set("documentRevision", document_revision);
                response.Set("actionRevision", action_revision);
                response.Set("origin", origin);
                response.Set("paymentKey", payment_key);
                response.Set("payee", payee);
                response.Set("currency", currency);
                response.Set("amountMinor", amount_minor);
                response.Set("scale", scale);
                std::move(reply).Run(std::move(response));
              },
              weak_factory_.GetWeakPtr(), lane, execution_id, payment_ref,
              selector, *bound, document, std::move(reply))),
          mojom::NativeControlTargetPtr(), mojom::NativePagePaymentTermsPtr()));
}

void BrowserAutomationHost::CommitPagePayment(
    const std::string& lane,
    const std::string& execution_id,
    const std::string& payment_ref,
    const std::string& document_revision,
    const std::string& action_revision,
    int64_t permit_expires_at_ms,
    PagePaymentCommitReply reply) {
  auto prepared = prepared_page_payments_.find(payment_ref);
  if (!BUILDFLAG(IS_MAC) || !HasNativeControls() ||
      prepared == prepared_page_payments_.end()) {
    std::move(reply).Run(std::string("changed"));
    return;
  }
  PreparedPagePayment payment = std::move(prepared->second);
  prepared_page_payments_.erase(prepared);
  const auto block = page_payment_blocked_tabs_.find(payment.tab);
  if (block == page_payment_blocked_tabs_.end() ||
      block->second.payment_ref != payment_ref) {
    std::move(reply).Run(std::string("changed"));
    return;
  }
  const auto* status = registry_.observers().GetStatus(lane);
  auto* frame = payment.document.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  if (payment.lane != lane || payment.execution_id != execution_id ||
      payment.document_revision != document_revision ||
      payment.action_revision != action_revision ||
      base::TimeTicks::Now() >= payment.expiry || !status ||
      status->status != LaneRunStatus::kRunning ||
      status->execution_id != execution_id || !registry_.RunIsOpen(lane) ||
      registry_.BoundTab(lane) != payment.tab ||
      !registry_.IsOwned(lane, payment.tab) ||
      registry_.GetControl(payment.tab) != Control::kAgent ||
      !IsTabVisible(payment.tab) || IsTabPrivate(payment.tab) || !frame ||
      !contents || contents->GetBrowserContext() != profile_ ||
      contents->GetPrimaryMainFrame() != frame || !frame->IsActive() ||
      frame->GetNavigationId() != payment.navigation_id ||
      url::Origin::Create(frame->GetLastCommittedURL()).Serialize() !=
          payment.origin ||
      !frame->GetLastCommittedURL().SchemeIs("https") ||
      IsMagicianUiUrl(frame->GetLastCommittedURL(), ui_origin) ||
      magican::HasNoAiSiteRule(contents) ||
      NativeInputTargetError(lane, payment.tab, frame).has_value() ||
      !PinNativeWheelInput(lane, payment.tab, *frame)) {
    ClearPagePaymentBlockIfOwned(payment.tab, payment_ref);
    std::move(reply).Run(std::string("changed"));
    return;
  }
  const int64_t now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  if (permit_expires_at_ms <= now_ms || permit_expires_at_ms - now_ms > 2000) {
    ClearPagePaymentBlockIfOwned(payment.tab, payment_ref);
    std::move(reply).Run(std::string("changed"));
    return;
  }
  const base::TimeTicks click_deadline =
      base::TimeTicks::Now() +
      base::Milliseconds(permit_expires_at_ms - now_ms);
  page_payment_blocked_tabs_[payment.tab] = PagePaymentBlock{
      .payment_ref = payment_ref,
      .expiry = base::TimeTicks::Max(),
  };
  auto& remote =
      NativeControlDocument::GetOrCreateForCurrentDocument(frame)->remote();
  if (!remote.is_connected()) {
    ClearPagePaymentBlockIfOwned(payment.tab, payment_ref);
    std::move(reply).Run(std::string("changed"));
    return;
  }
  // The browser re-admits the exact blocked tab and document before the
  // delayed read and again before releasing its result to the engine.
  auto current = base::BindRepeating(
      [](base::WeakPtr<BrowserAutomationHost> host, TabKey tab,
         const std::string& payment_ref, const std::string& lane,
         const std::string& execution_id, const NativeInputDocumentPin& document)
          -> content::RenderFrameHost* {
        if (!host || !host->HasNativeControls()) {
          return nullptr;
        }
        const auto block = host->page_payment_blocked_tabs_.find(tab);
        const auto* status = host->registry_.observers().GetStatus(lane);
        auto* frame = document.Resolve();
        auto* contents = host->ContentsFor(tab);
        if (block == host->page_payment_blocked_tabs_.end() ||
            block->second.payment_ref != payment_ref || !status ||
            status->status != LaneRunStatus::kRunning ||
            status->execution_id != execution_id ||
            host->registry_.BoundTab(lane) != tab || !frame || !contents ||
            contents->GetPrimaryMainFrame() != frame || !host->IsTabVisible(tab) ||
            host->IsTabPrivate(tab) || magican::HasNoAiSiteRule(contents) ||
            host->NativeInputTargetError(lane, tab, frame)) {
          return nullptr;
        }
        return frame;
      },
      weak_factory_.GetWeakPtr(), payment.tab, payment_ref, lane, execution_id,
      NativeInputDocumentPin{payment.document, payment.navigation_id});
  remote->CommitPagePayment(
      std::move(payment.target), std::move(payment.terms), click_deadline,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindPostTaskToCurrentDefault(base::BindOnce(
              [](base::WeakPtr<BrowserAutomationHost> host, TabKey tab,
                 std::string payment_ref,
                 CurrentPaymentFrame current,
                 PagePaymentCommitReply reply,
                 mojom::NativeControlDispatch dispatch,
                 const std::optional<base::UnguessableToken>& token) {
                if (host && dispatch == mojom::NativeControlDispatch::kRejected) {
                  host->ClearPagePaymentBlockIfOwned(tab, payment_ref);
                  std::move(reply).Run(std::string("changed"));
                  return;
                }
                if (dispatch != mojom::NativeControlDispatch::kDispatched ||
                    !token || !current.Run()) {
                  std::move(reply).Run(std::string("check_site"));
                  return;
                }
                auto [read, refused] = base::SplitOnceCallback(std::move(reply));
                if (!base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
                        FROM_HERE,
                        base::BindOnce(&ReadPagePaymentObservation,
                                       std::move(current), *token, std::move(read)),
                        base::Milliseconds(1200))) {
                  std::move(refused).Run(std::string("check_site"));
                }
              },
              weak_factory_.GetWeakPtr(), payment.tab, payment_ref,
              std::move(current), std::move(reply))),
          mojom::NativeControlDispatch::kUnconfirmed, std::nullopt));
}

bool BrowserAutomationHost::IsPagePaymentBlocked(TabKey tab) const {
  const auto blocked = page_payment_blocked_tabs_.find(tab);
  return blocked != page_payment_blocked_tabs_.end() &&
         base::TimeTicks::Now() < blocked->second.expiry;
}

void BrowserAutomationHost::ClearPagePaymentBlockIfOwned(
    TabKey tab,
    std::string_view payment_ref) {
  const auto blocked = page_payment_blocked_tabs_.find(tab);
  if (blocked != page_payment_blocked_tabs_.end() &&
      blocked->second.payment_ref == payment_ref) {
    page_payment_blocked_tabs_.erase(blocked);
  }
}

void BrowserAutomationHost::RetirePagePayment(const std::string& payment_ref) {
  auto prepared = prepared_page_payments_.find(payment_ref);
  if (prepared == prepared_page_payments_.end() ||
      base::TimeTicks::Now() < prepared->second.expiry) {
    return;
  }
  const TabKey tab = prepared->second.tab;
  prepared_page_payments_.erase(prepared);
  ClearPagePaymentBlockIfOwned(tab, payment_ref);
}

void BrowserAutomationHost::PrepareNativeControl(
    const std::string& lane,
    TabKey tab,
    const std::string& selector,
    NativeControlAction action,
    PrepareNativeControlReply reply) {
  using Error = NativeInputError;
  if (!HasNativeControls()) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }
  auto* contents = ContentsFor(tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (auto error = NativeInputTargetError(lane, tab, frame)) {
    std::move(reply).Run(base::unexpected(*error));
    return;
  }
  const GURL& url = frame->GetLastCommittedURL();
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  if (!url.SchemeIsHTTPOrHTTPS() || IsMagicianUiUrl(url, ui_origin) ||
      IsMagicianUiUrl(contents->GetVisibleURL(), ui_origin)) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }
  auto wheel = PinNativeWheelInput(lane, tab, *frame);
  if (!wheel) {
    std::move(reply).Run(base::unexpected(Error::kWheelHeld));
    return;
  }
  auto& remote =
      NativeControlDocument::GetOrCreateForCurrentDocument(frame)->remote();
  if (!remote.is_connected()) {
    std::move(reply).Run(base::unexpected(Error::kUnavailable));
    return;
  }

  const auto mojo_action = ToMojomAction(action);
  auto on_prepare = base::BindOnce(
      [](base::WeakPtr<BrowserAutomationHost> host, NativeWheelInput wheel,
         const std::string& lane, TabKey tab, NativeInputDocumentPin document,
         mojom::NativeControlAction action, PrepareNativeControlReply reply,
         mojom::NativeControlTargetPtr target) {
        auto* frame = document.Resolve();
        if (!host) {
          std::move(reply).Run(base::unexpected(Error::kTargetChanged));
          return;
        }
        if (auto error = host->NativeInputTargetError(lane, tab, frame)) {
          std::move(reply).Run(base::unexpected(*error));
          return;
        }
        if (host->ResolveNativeWheelInput(wheel) != frame) {
          std::move(reply).Run(base::unexpected(Error::kWheelHeld));
          return;
        }
        if (!target || target->node_id <= 0) {
          std::move(reply).Run(base::unexpected(Error::kUnavailable));
          return;
        }
        std::move(reply).Run(base::BindOnce(
            &DispatchNativeControl, std::move(host), wheel, lane, tab,
            std::move(document), std::move(target), action));
      },
      weak_factory_.GetWeakPtr(), *wheel, lane, tab,
      NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                             frame->GetNavigationId()},
      mojo_action, std::move(reply));
  remote->Prepare(selector, mojo_action,
                  mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                      base::BindPostTaskToCurrentDefault(std::move(on_prepare)),
                      mojom::NativeControlTargetPtr()));
}

std::optional<AutomationHost::NativeInputError>
BrowserAutomationHost::NativeInputTargetError(
    const std::string& lane,
    TabKey tab,
    content::RenderFrameHost* frame) const {
  if (registry_.GetControl(tab) == Control::kUser) {
    return NativeInputError::kUnderUserControl;
  }
  if (!wheel_controller_) {
    return NativeInputError::kUnavailable;
  }
  if (!frame || !registry_.RunIsOpen(lane) || !registry_.IsOwned(lane, tab) ||
      !frame->IsActive() || !frame->IsRenderFrameLive()) {
    return NativeInputError::kTargetChanged;
  }
  auto watcher = watchers_.find(tab);
  if (watcher == watchers_.end() || watcher->second->replacement_pending()) {
    return NativeInputError::kTargetChanged;
  }
  auto* contents = ContentsFor(tab);
  if (!profile_ || !contents ||
      contents->GetBrowserContext() != profile_.get() ||
      contents != watcher->second->web_contents() ||
      frame->GetMainFrame() != contents->GetPrimaryMainFrame() ||
      !MayAttachToURL(contents->GetLastCommittedURL(),
                      contents->GetWebUI() != nullptr) ||
      !MayAttachToURL(frame->GetLastCommittedURL(),
                      frame->GetWebUI() != nullptr)) {
    return NativeInputError::kTargetChanged;
  }
  // A tab-less target acts only inside its lane's own partition slot.
  if (tabless::IsTablessKey(tab) &&
      (!tabless_ || !tabless_->InLaneSlot(tab, frame))) {
    return NativeInputError::kTargetChanged;
  }
  return std::nullopt;
}

std::optional<uint64_t> BrowserAutomationHost::NativeWheelRevision(
    const std::string& lane,
    TabKey tab,
    content::RenderFrameHost& frame) const {
  if (NativeInputTargetError(lane, tab, &frame)) {
    return std::nullopt;
  }
  return wheel_controller_->AgentRevision(tab);
}

std::optional<uint64_t> BrowserAutomationHost::WheelMutationRevision(
    TabKey tab) const {
  if (wheel_controller_) {
    return wheel_controller_->AgentRevision(tab);
  }
  return 0;
}

int BrowserAutomationHost::ComposerBottomInset(TabKey tab) const {
  auto* contents = ContentsFor(tab);
  auto* page_tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  auto* browser = page_tab ? page_tab->GetBrowserWindowInterface() : nullptr;
  const auto* viewport =
      browser ? ComposerPageViewport::Get(browser->GetUnownedUserDataHost())
              : nullptr;
  return viewport ? viewport->BottomInset(*contents) : 0;
}

std::optional<std::string> BrowserAutomationHost::LiveRevision(
    const std::string& lane, TabKey tab) {
  auto* contents = ContentsFor(tab);
  const auto wheel = WheelMutationRevision(tab);
  if (!wheel || !contents || IsTablessLane(lane) || !IsTabVisible(tab) ||
      magican::NoAiTab(contents) || magican::HasNoAiSiteRule(contents) ||
      !contents->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() ||
      NativeInputTargetError(lane, tab, contents->GetPrimaryMainFrame())) {
    return std::nullopt;
  }
  return watchers_.at(tab)->LiveRevision(registry_.GrantGeneration(lane), *wheel);
}

std::string BrowserAutomationHost::LiveDocument(TabKey tab) const {
  auto it = watchers_.find(tab);
  return it == watchers_.end() ? std::string() : it->second->LiveDocument();
}

bool BrowserAutomationHost::IsTabVisible(TabKey tab) const {
  content::WebContents* contents = ContentsFor(tab);
  return contents &&
         contents->GetVisibility() == content::Visibility::VISIBLE;
}

bool BrowserAutomationHost::KeepWheelHeldTab(TabKey tab) const {
  return wheel_controller_ && wheel_controller_->HasUserHold(tab);
}

bool BrowserAutomationHost::IsUserDrivingLane(
    const std::string& lane,
    std::string_view execution_id) const {
  if (!wheel_controller_ || !HasControlConnection() || IsTablessLane(lane)) {
    return false;
  }
  size_t visible_count = 0;
  std::optional<TabKey> visible;
  std::optional<TabKey> foreground;
  for (TabKey key : registry_.OwnedTabs(lane)) {
    if (!IsTabVisible(key)) {
      continue;
    }
    ++visible_count;
    visible = key;
    const auto* tab = tabs::TabHandle(key).Get();
    const auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    if (window && window->IsActive() && tab->IsActivated()) {
      if (foreground) {
        return false;
      }
      foreground = key;
    }
  }

  // Hidden siblings do not obscure the visible lane. With several visible
  // targets, only the active pane in the active window can speak for it.
  const auto target = visible_count == 1 ? visible : foreground;
  // A generic paused status, sign-in handoff, or pending Resume is not a hold.
  return target && wheel_controller_->HasUserHold(*target) &&
         wheel_controller_->CanRequestResume(*target, lane, execution_id);
}

bool BrowserAutomationHost::AcceptsLaneStatus(const LaneStatus& status) const {
  return !wheel_controller_ || wheel_controller_->AcceptsStatus(status);
}

bool BrowserAutomationHost::RequestExecutionControl(
    std::string_view lane,
    std::string_view execution_id,
    std::string_view action,
    std::optional<TabKey> source_tab) {
  const auto parsed = ParseExecutionControlAction(action);
  if (!parsed || *parsed == ExecutionControlAction::kPause) {
    return false;
  }
  if (wheel_controller_ && *parsed == ExecutionControlAction::kResume) {
    if (!source_tab || !HasControlConnection()) {
      return false;
    }
    return wheel_controller_->RequestResume(*source_tab, lane, execution_id);
  }
  return SendExecutionControl(
      /*from_wheel=*/false, lane, execution_id, *parsed,
      base::Uuid::GenerateRandomV4().AsLowercaseString());
}

bool BrowserAutomationHost::SendExecutionControl(bool from_wheel,
                                                 std::string_view lane,
                                                 std::string_view execution_id,
                                                 ExecutionControlAction action,
                                                 std::string_view request_id) {
  const LaneStatus* status = registry_.observers().GetStatus(std::string(lane));
  if (!HasControlConnection() || !status ||
      status->execution_id != execution_id) {
    return false;
  }
  return SendControlEvent(
      "Magican.executionControlRequested",
      ExecutionControlParams(request_id, lane, execution_id, action,
                             from_wheel));
}

bool BrowserAutomationHost::SendPeerGrantRelease(
    std::string_view request_id,
    const PeerGrant& grant) {
  const LaneStatus* status = registry_.observers().GetStatus(grant.lane);
  if (!base::Uuid::ParseCaseInsensitive(request_id).is_valid() ||
      grant.lane.empty() || grant.execution_id.empty() ||
      !HasControlConnection() || !status ||
      !registry_.IsOwned(grant.lane, grant.tab_id) ||
      status->execution_id != grant.execution_id || !status->peer_grant ||
      *status->peer_grant != grant) {
    return false;
  }
  base::DictValue peer_grant;
  peer_grant.Set("workspaceId", grant.workspace_id);
  peer_grant.Set("tabId", grant.tab_id);
  peer_grant.Set("lane", grant.lane);
  peer_grant.Set("executionId", grant.execution_id);
  peer_grant.Set("generation", grant.generation);
  base::DictValue params;
  params.Set("requestId", std::string(request_id));
  params.Set("peerGrant", std::move(peer_grant));
  return SendControlEvent("Magican.peerGrantReleaseRequested", params);
}

bool BrowserAutomationHost::PeerGrantReleaseAcknowledged(
    std::string_view request_id,
    const PeerGrant& grant,
    std::string_view outcome) {
  return wheel_controller_ && wheel_controller_->OnPeerGrantReleaseAcknowledged(
                                  request_id, grant, outcome);
}

void BrowserAutomationHost::SetLessonTapeScope(
    int producer_tab,
    const content::WeakDocumentPtr& producer_document,
    const std::string& execution_id,
    const std::string& lesson_id,
    const std::string& tab_revision) {
  if (!wheel_controller_) {
    return;
  }
  const auto lane = wheel_controller_->LaneForExecution(execution_id);
  auto* contents = producer_tab ? ContentsFor(producer_tab) : nullptr;
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!lane || !contents || magican::NoAiTab(contents) ||
      !registry_.IsOwned(*lane, producer_tab) || !frame ||
      producer_document.AsRenderFrameHostIfValid() != frame) {
    wheel_controller_->SetLessonTapeScope(std::nullopt);
    return;
  }
  wheel_controller_->SetLessonTapeScope(wheel::LessonTapeScope{
      producer_tab, execution_id, lesson_id, tab_revision});
}

void BrowserAutomationHost::SetOriginalLessonFrameLookup(
    OriginalLessonFrameLookup lookup) {
  if (!original_lesson_frame_lookup_) {
    original_lesson_frame_lookup_ = std::move(lookup);
  }
}

std::optional<OriginalLessonExecution>
BrowserAutomationHost::ReadOriginalLessonExecution(
    std::string_view stage_id,
    std::string_view lesson_id,
    std::string_view tab_revision,
    std::string_view scope_key) {
  if (!wheel_controller_ || !original_lesson_frame_lookup_) {
    return std::nullopt;
  }
  auto* original = original_lesson_frame_lookup_.Run(stage_id, lesson_id,
                                                     tab_revision, scope_key);
  auto* contents =
      original ? content::WebContents::FromRenderFrameHost(original) : nullptr;
  const auto tab = contents ? KeyFor(contents) : std::nullopt;
  if (!tab || ContentsFor(*tab) != contents ||
      contents->GetPrimaryMainFrame() != original || !original->IsActive() ||
      IsTabPrivate(*tab)) {
    return std::nullopt;
  }
  const auto lane = registry_.LaneOf(*tab);
  if (!lane || IsEdgeLane(*lane) || lane->starts_with("stage-")) {
    return std::nullopt;
  }
  auto execution = wheel_controller_->ReadOriginalLessonExecution(*tab, *lane);
  if (!execution) {
    return std::nullopt;
  }
  return OriginalLessonExecution{std::move(*execution), *lane};
}

base::ScopedClosureRunner BrowserAutomationHost::BindOriginalLessonExecution(
    content::RenderFrameHost& original,
    const OriginalLessonExecution& execution,
    const std::string& lesson_id,
    const std::string& tab_revision) {
  auto* contents = content::WebContents::FromRenderFrameHost(&original);
  const auto tab = contents ? KeyFor(contents) : std::nullopt;
  if (!wheel_controller_ || !tab || ContentsFor(*tab) != contents ||
      contents->GetPrimaryMainFrame() != &original || !original.IsActive() ||
      IsTabPrivate(*tab) || IsEdgeLane(execution.lane) ||
      execution.lane.starts_with("stage-") ||
      !registry_.IsOwned(execution.lane, *tab)) {
    return {};
  }
  const auto current_execution =
      wheel_controller_->ReadOriginalLessonExecution(*tab, execution.lane);
  if (!current_execution ||
      *current_execution != execution.execution_id) {
    return {};
  }
  return wheel_controller_->BindOriginalLessonExecution(
      wheel::LessonTapeScope{*tab, execution.execution_id, lesson_id,
                             tab_revision},
      execution.lane);
}

bool BrowserAutomationHost::RecordLessonClick(
    const wheel::LessonTapeScope& scope,
    const std::string& lane,
    const std::string& request_id,
    bool user_input_took_wheel) {
  if (!HasControlConnection() || IsTabPrivate(scope.tab) ||
      !registry_.IsOwned(lane, scope.tab) || request_id.empty() ||
      lane.empty() || lane.size() > 128 || scope.execution_id.empty() ||
      scope.execution_id.size() > 256 || scope.lesson_id.empty() ||
      scope.lesson_id.size() > 256 || scope.tab_revision.empty() ||
      scope.tab_revision.size() > 256 || !wheel_controller_ ||
      !wheel_controller_->CanRecordLessonClick(
          scope, lane, base::TimeTicks::Now(), user_input_took_wheel)) {
    return false;
  }
  base::DictValue params;
  params.Set("requestId", request_id);
  params.Set("lane", lane);
  params.Set("executionId", scope.execution_id);
  params.Set("lessonId", scope.lesson_id);
  params.Set("tabRevision", scope.tab_revision);
  return SendControlEvent("Magican.lessonClickRecorded", params);
}

std::optional<TabKey> BrowserAutomationHost::FindWheelHandoffTab(
    std::string_view target_id) const {
  scoped_refptr<content::DevToolsAgentHost> agent_host =
      content::DevToolsAgentHost::GetForId(std::string(target_id));
  auto* contents = agent_host ? agent_host->GetWebContents() : nullptr;
  if (!profile_ || !contents || contents->IsBeingDestroyed() ||
      contents->GetBrowserContext() != profile_.get() ||
      content::DevToolsAgentHost::GetOrCreateFor(contents) != agent_host ||
      !MayAttachToURL(contents->GetLastCommittedURL(),
                      contents->GetWebUI() != nullptr)) {
    return std::nullopt;
  }
  return KeyFor(contents);
}

void BrowserAutomationHost::ReadSnapshotStructure(TabKey tab,
                                                  SnapshotReply reply) {
  auto* contents = ContentsFor(tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || magican::NoAiTab(contents) || KeyFor(contents) != tab ||
      !frame->IsActive() || !frame->IsRenderFrameLive()) {
    std::move(reply).Run(base::unexpected(SnapshotError::kUnavailable));
    return;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(
      std::u16string(SnapshotStructureScript()),
      base::BindOnce(
          [](content::WeakDocumentPtr document, int64_t navigation_id, GURL url,
             scoped_refptr<NoAiCancellation> privacy,
             base::OnceClosure before_validation, SnapshotReply reply,
             base::Value value) {
            if (before_validation) {
              std::move(before_validation).Run();
            }
            auto* frame = document.AsRenderFrameHostIfValid();
            auto* contents =
                frame ? content::WebContents::FromRenderFrameHost(frame)
                      : nullptr;
            if (!contents || privacy->data.IsSet() ||
                contents->GetPrimaryMainFrame() != frame ||
                !frame->IsActive() ||
                frame->GetNavigationId() != navigation_id ||
                frame->GetLastCommittedURL() != url) {
              std::move(reply).Run(
                  base::unexpected(SnapshotError::kDocumentChanged));
              return;
            }
            auto snapshot = DecodeSnapshotStructure(std::move(value));
            if (!snapshot) {
              std::move(reply).Run(
                  base::unexpected(SnapshotError::kUnavailable));
              return;
            }
            std::move(reply).Run(std::move(*snapshot));
          },
          frame->GetWeakDocumentPtr(), frame->GetNavigationId(),
          frame->GetLastCommittedURL(), GetNoAiCancellation(contents),
          std::move(before_snapshot_validation_for_testing_), std::move(reply)),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

bool BrowserAutomationHost::ContextualAssistAvailable() {
  return magican::menus::IsNativeAutomationEnabled();
}

bool BrowserAutomationHost::TabManagementAvailable() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) &&
         magican::menus::IsNativeAutomationEnabled();
}

bool BrowserAutomationHost::CheckFirstDropNoteSource(
    const base::DictValue& params) {
  return profile_ &&
         magican::welcome::first_drop::CheckNoteQuizSource(*profile_, params);
}

void BrowserAutomationHost::HandleTabManagementRequest(
    AutomationSession* session,
    BrowserLevelAction action,
    const base::DictValue& params,
    ControlReply reply) {
  if (!tab_management_) {
    tab_management_ = std::make_unique<tabs_ui::TabManagement>();
  }
  tab_management_->HandleRequest(session, AutomationProfile(), action, params,
                                 std::move(reply));
}

void BrowserAutomationHost::ProbeContextualAssist(ControlReply reply) {
  magican::menus::ProbeContextualAssist(AutomationProfile(), std::move(reply));
}

base::UnguessableToken BrowserAutomationHost::PrepareTapePointerRelease(
    const LaneCommand& command) {
  auto* contents = ContentsFor(command.tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !InLanePartition(command.tab) ||
      NativeInputTargetError(command.lane, command.tab, frame)) {
    return {};
  }
  const auto revision = WheelMutationRevision(command.tab);
  if (!revision) {
    return {};
  }
  auto current = base::BindRepeating(
      [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
         TabKey tab, NativeInputDocumentPin pin, uint64_t revision) {
        auto* frame = pin.Resolve();
        return host && frame && host->InLanePartition(tab) &&
               !host->NativeInputTargetError(lane, tab, frame) &&
               host->WheelMutationRevision(tab) == revision;
      },
      weak_factory_.GetWeakPtr(), command.lane, command.tab,
      NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                             frame->GetNavigationId()},
      *revision);
  const auto token = base::UnguessableToken::Create();
  return registry_.NoteTapePointerRelease(command, token, std::move(current))
             ? token
             : base::UnguessableToken();
}

base::UnguessableToken BrowserAutomationHost::PrepareTapeInputWitness(
    const LaneCommand& command) {
  auto* contents = ContentsFor(command.tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !InLanePartition(command.tab) ||
      NativeInputTargetError(command.lane, command.tab, frame)) {
    return {};
  }
  const auto revision = WheelMutationRevision(command.tab);
  if (!revision) {
    return {};
  }
  auto current = base::BindRepeating(
      [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
         TabKey tab, NativeInputDocumentPin pin, uint64_t revision) {
        auto* frame = pin.Resolve();
        return host && frame && host->InLanePartition(tab) &&
               !host->NativeInputTargetError(lane, tab, frame) &&
               host->WheelMutationRevision(tab) == revision;
      },
      weak_factory_.GetWeakPtr(), command.lane, command.tab,
      NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                             frame->GetNavigationId()},
      *revision);
  const auto token = base::UnguessableToken::Create();
  return registry_.NoteTapePointerRelease(command, token, std::move(current))
             ? token
             : base::UnguessableToken();
}

void BrowserAutomationHost::PrepareTapeDocumentWitness(
    const LaneCommand& command) {
  auto* contents = ContentsFor(command.tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !InLanePartition(command.tab) ||
      NativeInputTargetError(command.lane, command.tab, frame)) {
    return;
  }
  const auto revision = WheelMutationRevision(command.tab);
  if (!revision) {
    return;
  }
  auto current = base::BindRepeating(
      [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
         TabKey tab, NativeInputDocumentPin pin, uint64_t revision) {
        auto* frame = pin.Resolve();
        return host && frame && host->InLanePartition(tab) &&
               !host->NativeInputTargetError(lane, tab, frame) &&
               host->WheelMutationRevision(tab) == revision;
      },
      weak_factory_.GetWeakPtr(), command.lane, command.tab,
      NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                             frame->GetNavigationId()},
      *revision);
  registry_.NoteTapeAdmissionPin(command, std::move(current));
}

void BrowserAutomationHost::ConfirmTapeDocumentWitness(
    const LaneCommand& command) {
  registry_.ConfirmTapeAdmissionWitness(command);
}

void BrowserAutomationHost::NoteTapeNativeScroll(const LaneCommand& command) {
  PrepareTapeDocumentWitness(command);
  ConfirmTapeDocumentWitness(command);
}

void BrowserAutomationHost::PrepareTapeNavigation(
    const LaneCommand& command,
    const GURL& expected_url) {
  auto* contents = ContentsFor(command.tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !InLanePartition(command.tab) ||
      NativeInputTargetError(command.lane, command.tab, frame)) {
    return;
  }
  registry_.NoteTapeNavigation(command, expected_url,
                               frame->GetNavigationId());
}

void BrowserAutomationHost::OnPrimaryNavigationStarted(
    TabKey tab,
    int64_t navigation_id,
    const base::UnguessableToken& loader_id) {
  registry_.NoteTapeNavigationStarted(tab, navigation_id, loader_id);
}

void BrowserAutomationHost::OnPrimaryNavigationCommitted(
    TabKey tab,
    int64_t navigation_id,
    bool succeeded,
    const base::UnguessableToken& loader_id) {
  auto* contents = ContentsFor(tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  const auto lane = registry_.LaneOf(tab);
  const auto revision = WheelMutationRevision(tab);
  base::RepeatingCallback<bool()> current;
  if (succeeded && frame && lane && revision &&
      !NativeInputTargetError(*lane, tab, frame)) {
    current = base::BindRepeating(
        [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
           TabKey tab, NativeInputDocumentPin pin, uint64_t revision) {
          auto* frame = pin.Resolve();
          return host && frame && host->InLanePartition(tab) &&
                 !host->NativeInputTargetError(lane, tab, frame) &&
                 host->WheelMutationRevision(tab) == revision;
        },
        weak_factory_.GetWeakPtr(), *lane, tab,
        NativeInputDocumentPin{frame->GetWeakDocumentPtr(),
                               frame->GetNavigationId()},
        *revision);
  }
  registry_.NoteTapeNavigationCommitted(
      tab, navigation_id, frame ? frame->GetLastCommittedURL() : GURL(),
      succeeded, loader_id, std::move(current));
}

void BrowserAutomationHost::ConfirmTapeNavigation(
    const LaneCommand& command,
    const std::optional<base::UnguessableToken>& loader_id,
    bool require_loader_id) {
  registry_.ConfirmTapeNavigation(command, loader_id, require_loader_id);
}

void BrowserAutomationHost::CancelTapeNavigation(
    const LaneCommand& command) {
  registry_.CancelTapeNavigation(command);
}

void BrowserAutomationHost::CaptureTapeFrame(
    const std::string& lane,
    const std::string& execution_id,
    const std::optional<std::string>& target_id,
    std::optional<int64_t> tape_receipt_id,
    ControlReply reply) {
  auto unavailable = [&reply] {
    std::move(reply).Run(
        base::unexpected(std::string("tape frame unavailable")));
  };
  const auto tabs = registry_.OwnedTabs(lane);
  if (!wheel_controller_) {
    unavailable();
    return;
  }
  // A missing target keeps compatibility with single-tab lanes. An explicit
  // target never falls back to a different tab, even when the lane owns one.
  std::optional<TabKey> selected;
  if (target_id) {
    const auto target = FindTarget(*target_id);
    if (target && registry_.IsOwned(lane, target->tab)) {
      selected = target->tab;
    }
  } else if (tabs.size() == 1) {
    selected = tabs.front();
  }
  if (!selected) {
    unavailable();
    return;
  }
  const TabKey tab = *selected;
  auto* contents = ContentsFor(tab);
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (IsPagePaymentBlocked(tab) || !InLanePartition(tab) || !frame ||
      NativeInputTargetError(lane, tab, frame)) {
    unavailable();
    return;
  }
  const auto revision =
      wheel_controller_->TapeCaptureRevision(tab, execution_id);
  if (!revision) {
    unavailable();
    return;
  }
  const auto capture_target = TargetIdFor(tab);
  if ((target_id && target_id != capture_target) ||
      (tape_receipt_id &&
       (!capture_target ||
        !registry_.IsTapeWorkActionCurrent(lane, execution_id, tab,
                                           *capture_target, *tape_receipt_id)))) {
    unavailable();
    return;
  }
  const NativeInputDocumentPin document{frame->GetWeakDocumentPtr(),
                                        frame->GetNavigationId()};
  auto still_valid = base::BindRepeating(
      [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
         const std::string& execution_id, TabKey tab,
         NativeInputDocumentPin document, uint64_t revision,
         const std::optional<std::string>& target_id,
         std::optional<int64_t> tape_receipt_id) {
        auto* frame = document.Resolve();
        return host && host->wheel_controller_ && frame &&
               host->InLanePartition(tab) &&
               !host->NativeInputTargetError(lane, tab, frame) &&
               host->TargetIdFor(tab) == target_id &&
               (!tape_receipt_id ||
                (target_id && host->registry_.IsTapeWorkActionCurrent(
                                  lane, execution_id, tab, *target_id,
                                  *tape_receipt_id))) &&
               host->wheel_controller_->TapeCaptureRevision(
                   tab, execution_id) == revision;
      },
      weak_factory_.GetWeakPtr(), lane, execution_id, tab, document, *revision,
      capture_target, tape_receipt_id);
  auto capture = base::BindOnce(
      [](base::WeakPtr<BrowserAutomationHost> host, const std::string& lane,
         const std::string& execution_id, TabKey tab, ControlReply reply,
         std::optional<std::string> target, std::optional<int64_t> receipt_id,
         base::RepeatingCallback<bool()> still_valid,
         mojom::TapePointerReleaseDescriptionPtr description) {
        if (!still_valid.Run()) {
          std::move(reply).Run(
              base::unexpected(std::string("tape frame unavailable")));
          return;
        }
        menus::CaptureVisibleTabPng(
            host->ContentsFor(tab), std::move(still_valid),
            base::MakeRefCounted<menus::VisibleTabCaptureCancellation>(),
            base::BindOnce(
                [](base::WeakPtr<BrowserAutomationHost> host,
                   const std::string& lane, const std::string& execution_id,
                   TabKey tab, ControlReply reply,
                   std::optional<std::string> target,
                   std::optional<int64_t> receipt_id,
                   mojom::TapePointerReleaseDescriptionPtr description,
                   base::expected<std::string, std::string> png) {
                  constexpr size_t kMaxEncodedTapePng = 3 * 1024 * 1024;
                  if (!png || png->empty() ||
                      png->size() > kMaxEncodedTapePng) {
                    std::move(reply).Run(base::unexpected(
                        std::string("tape frame unavailable")));
                    return;
                  }
                  base::DictValue result;
                  result.Set("png", std::move(*png));
                  result.Set("captureDriver", "agent");
                  if (receipt_id) {
                    const auto receipt = base::NumberToString(*receipt_id);
                    result.Set("tapeReceiptId", receipt);
                    if (host && target) {
                      auto& registry = host->registry();
                      const auto work_action = registry.ReadTapeWorkActionKind(
                          lane, execution_id, tab, *target, *receipt_id);
                      const auto* button = registry.ReadTapeButton(
                          lane, execution_id, tab, *target, *receipt_id);
                      const auto* browser = registry.ReadTapeWitness(
                          lane, execution_id, tab, *target, *receipt_id);
                      const bool has_token =
                          !registry
                               .ReadTapePointerRelease(lane, execution_id, tab,
                                                       *target, *receipt_id)
                               .is_empty();
                      std::string_view role;
                      const std::optional<std::string>* name = nullptr;
                      if (button && work_action == "pointer_release") {
                        role = "button";
                        name = &button->name;
                      } else if (browser && IsRoleAllowedForTapeAction(
                                                 work_action, browser->role)) {
                        role = browser->role;
                      } else if (has_token && description &&
                                 IsRoleAllowedForTapeAction(
                                     work_action, description->role)) {
                        role = description->role;
                        name = &description->name;
                      }
                      if (!role.empty()) {
                        result.Set("controlReceiptId", receipt);
                        result.Set("controlRole", role);
                        if ((work_action == "pointer_release" ||
                             work_action == "touch") &&
                            role != "textbox" && role != "combobox" && name &&
                            *name && (*name)->size() <= 640) {
                          result.Set("controlNameSource", "accessible_name");
                          result.Set("controlName", **name);
                        }
                      }
                    }
                  }
                  if (target) {
                    result.Set("targetId", std::move(*target));
                  }
                  std::move(reply).Run(std::move(result));
                },
                host, lane, execution_id, tab, std::move(reply),
                std::move(target), receipt_id, std::move(description)));
      },
      weak_factory_.GetWeakPtr(), lane, execution_id, tab, std::move(reply),
      capture_target, tape_receipt_id, std::move(still_valid));
  const auto witness =
      tape_receipt_id && capture_target
          ? registry_.ReadTapePointerRelease(lane, execution_id, tab,
                                             *capture_target, *tape_receipt_id)
          : base::UnguessableToken();
  if (witness.is_empty()) {
    std::move(capture).Run(nullptr);
    return;
  }
  // Description is optional. A renderer that does not answer promptly must
  // not hold up the ordinary Tape capture.
  auto pending = base::MakeRefCounted<base::RefCountedData<decltype(capture)>>(
      std::move(capture));
  auto finish =
      [](scoped_refptr<base::RefCountedData<decltype(capture)>> pending,
         mojom::TapePointerReleaseDescriptionPtr description) {
        if (pending->data) {
          std::move(pending->data).Run(std::move(description));
        }
      };
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(finish, pending,
                     mojom::TapePointerReleaseDescriptionPtr()),
      base::Milliseconds(100));
  NativeControlDocument::GetOrCreateForCurrentDocument(frame)
      ->remote()
      ->TakeTapePointerRelease(witness,
                               mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                                   base::BindOnce(finish, std::move(pending)),
                                   mojom::TapePointerReleaseDescriptionPtr()));
}

void BrowserAutomationHost::CaptureContextualAssistTab(
    std::optional<ContextualAssistCaptureTarget> target,
    ControlReply reply) {
  magican::menus::CaptureContextualAssistTab(
      AutomationProfile(), std::move(target), std::move(reply));
}

bool BrowserAutomationHost::SetWhatsAppRing(std::string_view phase,
                                            std::string_view call_id,
                                            std::string_view reason) {
  // The page signals run only with the switch (P1-signals); the call
  // controller applies the view only while its poll latch is set, and only
  // for its current call.
  if (!magican::menus::IsNativeAutomationEnabled()) {
    return false;
  }
  magican::signals::OnWhatsAppRingPushed(phase, call_id, reason);
  return true;
}

bool BrowserAutomationHost::SetSyncEndpoint(std::string_view origin,
                                            std::string_view token) {
  // Profile sync's local hub (chrome/browser/magican/sync). Kept in memory
  // only; an endpoint that is not a loopback origin and token is refused and
  // changes nothing.
  std::optional<magican::sync::LocalSyncEndpoint> endpoint;
  if (!magican::sync::ParseLocalSyncEndpoint(origin, token, &endpoint)) {
    return false;
  }
  magican::sync::SetLocalSyncEndpoint(std::move(endpoint));
  return true;
}

base::CallbackListSubscription BrowserAutomationHost::AddControlConnectionObserver(
    base::RepeatingCallback<void(bool)> callback) {
  return control_connection_observers_.Add(std::move(callback));
}

void BrowserAutomationHost::OnSelectionSaveReceipt(
    const std::string& capture_id) {
  menus::CompleteSelectionSaveReceipt(capture_id);
}

void BrowserAutomationHost::OnControlSessionOpened(
    AutomationSession* session) {
  const bool already_connected = HasControlConnection();
  control_sessions_.push_back(session);
  if (!already_connected) {
    if (tabless_) {
      tabless_->OnControlConnectionChanged(true);
    }
    control_connection_observers_.Notify(true);
    if (wheel_controller_) {
      // The session must finish registering before a failed send can remove it.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(
              [](base::WeakPtr<BrowserAutomationHost> host) {
                if (host && host->HasControlConnection()) {
                  host->wheel_controller_->OnControlConnectionChanged(true);
                }
              },
              weak_factory_.GetWeakPtr()));
    }
  }
}

#if BUILDFLAG(IS_MAC)
namespace {
BASE_FEATURE(kMagicanAppTapePlayback, base::FEATURE_ENABLED_BY_DEFAULT);
}  // namespace

void BrowserAutomationHost::HandleAppTapePlayback(AutomationSession* session,
                                                  BrowserLevelAction action,
                                                  const base::DictValue& params,
                                                  ControlReply reply) {
  if (base::FeatureList::IsEnabled(kMagicanAppTapePlayback)) {
    if (!app_tape_playback_) {
      app_tape_playback_ = std::make_unique<AppTapePlaybackController>(registry_);
    }
    app_tape_playback_->Handle(*session, action, params, std::move(reply));
    return;
  }
  AutomationHost::HandleAppTapePlayback(session, action, params,
                                        std::move(reply));
}
#endif

void BrowserAutomationHost::OnControlSessionClosed(
    AutomationSession* session) {
#if BUILDFLAG(IS_MAC)
  if (app_tape_playback_) {
    app_tape_playback_->Forget(session);
  }
#endif
  if (tab_management_) {
    tab_management_->ForgetSession(session);
  }
  if (std::erase(control_sessions_, session) && !HasControlConnection()) {
    if (tabless_) {
      tabless_->OnControlConnectionChanged(false);
    }
    if (wheel_controller_) {
      wheel_controller_->OnControlConnectionChanged(false);
    }
    control_connection_observers_.Notify(false);
  }
}

void BrowserAutomationHost::CutScopedSessions(const std::string& lane) {
  // A copy: CloseFromLaneEnd drops a session from this list once its close
  // callback destroys it. The callback posts that destroy, as the control
  // event loop copies its recipients before sending.
  const std::vector<raw_ptr<AutomationSession>> sessions = lane_sessions_;
  for (AutomationSession* session : sessions) {
    if (session->lane() && *session->lane() == lane) {
      session->CloseFromLaneEnd();
    }
  }
}

void BrowserAutomationHost::CutDelegatedSessions(const std::string& lane) {
  // Same copy as CutScopedSessions. Only a fill or a viewer. An agent of
  // the lane stays up; a scoped closeLane does not end its session.
  const std::vector<raw_ptr<AutomationSession>> sessions = lane_sessions_;
  for (AutomationSession* session : sessions) {
    if (session->delegated() && session->lane() && *session->lane() == lane) {
      session->CloseFromLaneEnd();
    }
  }
}

void BrowserAutomationHost::OnScopedSessionOpened(AutomationSession* session) {
  lane_sessions_.push_back(session);
}

void BrowserAutomationHost::OnScopedSessionClosed(AutomationSession* session) {
  std::erase(lane_sessions_, session);
}

bool BrowserAutomationHost::CloseTabUnlessUserKeepsIt(TabKey tab) {
  // Nobody can touch an offscreen target: nothing keeps it.
  if (tabless::IsTablessKey(tab)) {
    return CloseTab(tab);
  }
  auto watcher = watchers_.find(tab);
  auto* live_tab = tabs::TabHandle(tab).Get();
  if (live_tab && watcher != watchers_.end() &&
      watcher->second->web_contents() == live_tab->GetContents() &&
      watcher->second->user_touched()) {
    // The revoke sweep can release this tab's lane ownership without closing
    // it. A native user interaction or a beforeunload refusal keeps it open.
    return true;
  }
  return CloseTab(tab);
}

Profile* BrowserAutomationHost::GetAutomationProfile() {
  return AutomationProfile();
}

std::string BrowserAutomationHost::MintTapeBranchGrant(
    base::DictValue source,
    base::RepeatingCallback<bool()> still_current) {
  AutomationSession* connection = nullptr;
  for (AutomationSession* session : control_sessions_) {
    if (session->CanContinueTapeBranch()) {
      if (connection) {
        return {};
      }
      connection = session;
    }
  }
  return connection ? connection->MintTapeBranchGrant(std::move(source),
                                                      std::move(still_current))
                    : std::string();
}

std::string BrowserAutomationHost::MintOriginalLessonGrant(
    base::DictValue expected,
    OriginalLessonDispatch dispatch) {
  AutomationSession* connection = nullptr;
  for (AutomationSession* session : control_sessions_) {
    if (!session->CanRunOriginalLessonStep()) {
      continue;
    }
    // A grant must have one unambiguous recipient.
    if (connection) {
      return {};
    }
    connection = session;
  }
  return connection ? connection->MintOriginalLessonGrant(std::move(expected),
                                                          std::move(dispatch))
                    : std::string();
}

bool BrowserAutomationHost::HasVerifiedControlConnection() const {
  return std::ranges::any_of(control_sessions_, [](const auto& session) {
    return session->has_verified_peer();
  });
}

bool BrowserAutomationHost::OwnsTab(content::WebContents& contents) const {
  const auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents);
  return tab && !magican::NoAiTab(&contents) &&
         registry_.LaneOf(tab->GetHandle().raw_value()).has_value();
}

bool BrowserAutomationHost::SendControlEvent(std::string_view method,
                                             const base::DictValue& params) {
  // Every open control connection gets it; Magician dedupes on the payload's
  // capture_id (notes.rs:2524-2577). Sending never closes a session
  // synchronously. True only if a connection took it for writing: a session
  // that is closing, or whose outbound queue is full, does not count
  // (contract v1 §9.3; swap-codex-P1signals-r2 #5, swap-X3-C2-followups-r2).
  bool accepted = false;
  const bool carries_page_data = method == signals::kAmbientSignalsBatchEvent ||
                                 method == menus::kSaveSelectionToNotesEvent;
  const auto cancellation =
      carries_page_data ? GetSnapshotOutputCancellation() : nullptr;
  // A copy: a session that closes, or whose transport refuses the frame,
  // leaves control_sessions_ at once, so the loop must not depend on the
  // list staying put.
  const std::vector<raw_ptr<AutomationSession>> recipients = control_sessions_;
  for (AutomationSession* session : recipients) {
    if (session->SendControlEvent(method, params, cancellation)) {
      accepted = true;
    }
  }
  return accepted;
}

Profile* BrowserAutomationHost::AutomationProfile() {
  if (profile_) {
    return profile_;
  }
  Profile* profile = nullptr;
  if (profile_path_.empty()) {
    // First choice. GetLastUsedProfile() may load a profile with blocking I/O
    // on the UI thread (profile_manager.h:82-92); a loaded one is enough.
    Profile* last_used = ProfileManager::GetLastUsedProfileIfLoaded();
    if (!last_used) {
      return nullptr;
    }
    profile = last_used->GetOriginalProfile();
    profile_path_ = profile->GetPath();
  } else {
    // The pinned profile, if it is loaded again; never another one.
    ProfileManager* manager = g_browser_process->profile_manager();
    profile = manager ? manager->GetProfileByPath(profile_path_) : nullptr;
    if (!profile) {
      return nullptr;
    }
  }
  profile_ = profile;
  profile_observation_.Observe(profile_.get());
  return profile_;
}

void BrowserAutomationHost::OnProfileWillBeDestroyed(Profile* profile) {
  if (profile == profile_) {
    if (tabless_) {
      tabless_->OnProfileWillBeDestroyed();
    }
    profile_observation_.Reset();
    profile_ = nullptr;
    if (wheel_controller_) {
      wheel_controller_->ClearTabs();
    }
  }
}

tabs::TabInterface* BrowserAutomationHost::AutomatableTab(
    content::WebContents* contents) {
  if (!contents || magican::NoAiTab(contents)) {
    return nullptr;
  }
  // Only regular tabs of the automation profile: no incognito, no other
  // profile, no devtools or app windows without a tab.
  Profile* profile = AutomationProfile();
  if (!profile ||
      Profile::FromBrowserContext(contents->GetBrowserContext()) != profile) {
    return nullptr;
  }
  return tabs::TabInterface::MaybeGetFromContents(contents);
}

LaneRegistry& BrowserAutomationHost::registry() {
  return registry_;
}

std::string BrowserAutomationHost::BrowserProduct() {
  return base::StrCat(
      {version_info::GetProductName(), "/", version_info::GetVersionNumber()});
}

std::optional<TabTarget> BrowserAutomationHost::TargetFor(
    content::WebContents* contents) {
  if (magican::NoAiTab(contents)) {
    return std::nullopt;
  }
  // A popup seen for the first time since it got its tab joins its lane
  // before it is listed.
  TryClaimPendingPopup(contents);
  // Pins the automation profile on first use, as AutomatableTab did.
  AutomationProfile();
  const std::optional<TabKey> key = KeyFor(contents);
  if (!key) {
    return std::nullopt;
  }
  scoped_refptr<content::DevToolsAgentHost> agent_host =
      content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!agent_host) {
    return std::nullopt;
  }
  const GURL url = contents->GetLastCommittedURL();
  // F3: a tab the client cannot attach to is not listed either.
  if (!MayAttachToURL(url, /*is_webui=*/contents->GetWebUI() != nullptr)) {
    return std::nullopt;
  }
  TabTarget target;
  target.target_id = agent_host->GetId();
  target.tab = *key;
  target.url = url.spec();
  target.title = base::UTF16ToUTF8(contents->GetTitle());
  Watch(target.tab, contents);
  return target;
}

std::vector<TabTarget> BrowserAutomationHost::ListTabs() {
  std::vector<TabTarget> targets;
  for (const scoped_refptr<content::DevToolsAgentHost>& agent_host :
       content::DevToolsAgentHost::GetOrCreateAll()) {
    if (agent_host->GetType() != content::DevToolsAgentHost::kTypePage) {
      continue;
    }
    content::WebContents* contents = agent_host->GetWebContents();
    // Only a tab's own main-frame host; prerendered pages and frames have
    // their own hosts.
    if (!contents ||
        content::DevToolsAgentHost::GetOrCreateFor(contents) != agent_host) {
      continue;
    }
    if (std::optional<TabTarget> target = TargetFor(contents)) {
      targets.push_back(std::move(*target));
    }
  }
  // Contract v1.3: offscreen targets. Upstream DevTools types them "other"
  // (ChromeDevToolsManagerDelegate::GetTargetType), so the loop above
  // skipped them; a restricted client sees them as pages.
  if (tabless_) {
    for (TabKey key : tabless_->LiveKeys()) {
      if (std::optional<TabTarget> target =
              TargetFor(tabless_->Contents(key))) {
        targets.push_back(std::move(*target));
      }
    }
  }
  return targets;
}

std::optional<TabTarget> BrowserAutomationHost::FindTarget(
    std::string_view target_id) {
  scoped_refptr<content::DevToolsAgentHost> agent_host =
      content::DevToolsAgentHost::GetForId(std::string(target_id));
  if (!agent_host) {
    return std::nullopt;
  }
  content::WebContents* contents = agent_host->GetWebContents();
  if (!contents ||
      content::DevToolsAgentHost::GetOrCreateFor(contents) != agent_host) {
    return std::nullopt;
  }
  return TargetFor(contents);
}

std::optional<std::string> BrowserAutomationHost::TargetIdFor(
    TabKey tab) const {
  content::WebContents* contents = ContentsFor(tab);
  if (!contents || magican::NoAiTab(contents)) {
    return std::nullopt;
  }
  scoped_refptr<content::DevToolsAgentHost> agent =
      content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!agent) {
    return std::nullopt;
  }
  return agent->GetId();
}

std::optional<TabTarget> BrowserAutomationHost::CreateTab(
    const std::string& lane,
    const std::string& url,
    bool background) {
  Profile* profile = AutomationProfile();
  if (!profile) {
    return std::nullopt;
  }
  // Contract v1.3.1: an isolated visible lane's tab opens in its own window
  // and slot partition, or not at all.
  if (tabless_ && tabless_->IsIsolatedLane(lane)) {
    content::WebContents* isolated =
        CreateIsolatedTab(lane, profile, GURL(url));
    std::optional<TabTarget> target = TargetFor(isolated);
    // A later contents swap of this tab must stay in the lane's jar (X1
    // C-2): a discard replacement leaves the lane.
    if (target) {
      NoteLanePartitionTab(target->tab, isolated);
    }
    return target;
  }
  // A task tab never takes the owner's focus, so `background` is moot
  // (actions_tabs_windows.js:92).
  content::WebContents* contents = nullptr;
  if (BrowserWindowInterface* window = LiveSurfaceWindow(lane)) {
    NavigateParams params(window, GURL(url), ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
    params.disposition = WindowOpenDisposition::kNewBackgroundTab;
    params.tabstrip_add_types |= AddTabTypes::ADD_MAGICAN_OWNED;
    params.group = surfaces_[lane].group;
    Navigate(&params);
    contents = params.navigated_or_inserted_contents;
  } else {
    const auto surface = surfaces_.find(lane);
    if (surface != surfaces_.end() && surface->second.source_window_required) {
      return std::nullopt;
    }
    contents = OpenInNewSurface(lane, profile, GURL(url));
  }
  auto target = TargetFor(contents);
  const auto presentation = presentations_.find(lane);
  const auto stage_window = surfaces_.find(lane);
  if (target && presentation != presentations_.end() &&
      presentation->second.surface == SurfaceKind::kOwnWindow &&
      presentation->second.teach_stage && stage_window != surfaces_.end()) {
    const auto& teach_stage = *presentation->second.teach_stage;
    // Only CreateTab can install this marker. BindTab, adoption, popup
    // discovery and contents replacement never pick up a lesson purpose.
    purposes::RegisterTeachStageTab(
        *contents,
        {tab_groups::TabGroupPurposeKind::kLesson, teach_stage.lesson_id,
         teach_stage.storage_scope},
        base::BindRepeating(
            [](base::WeakPtr<BrowserAutomationHost> host,
               base::WeakPtr<content::WebContents> created,
               const std::string& lane, TabKey key, SessionID window,
               const TeachStagePurpose& purpose) {
              if (!host || !created || !host->registry_.RunIsOpen(lane) ||
                  !host->registry_.IsOwned(lane, key)) {
                return false;
              }
              const auto current = host->presentations_.find(lane);
              const auto* tab = tabs::TabHandle(key).Get();
              const auto* browser =
                  tab ? tab->GetBrowserWindowInterface() : nullptr;
              return current != host->presentations_.end() &&
                     current->second.teach_stage == purpose && browser &&
                     browser->GetSessionID() == window &&
                     tab->GetContents() == created.get();
            },
            weak_factory_.GetWeakPtr(), contents->GetWeakPtr(), lane,
            target->tab, stage_window->second.window, teach_stage));
  }
  return target;
}

BrowserWindowInterface* BrowserAutomationHost::LiveSurfaceWindow(
    const std::string& lane) {
  auto it = surfaces_.find(lane);
  if (it == surfaces_.end()) {
    return nullptr;
  }
  BrowserWindowInterface* window =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(
          it->second.window);
  // forget_thread_window: a closed window is made again (cdp_proxy.rs:2498).
  // So is a group the user ungrouped or closed.
  if (!window || window->IsDeleteScheduled() ||
      window->GetProfile() != AutomationProfile() ||
      (it->second.group &&
       !window->GetTabStripModel()->group_model()->ContainsTabGroup(
           *it->second.group))) {
    if (!it->second.source_window_required) {
      surfaces_.erase(it);
    }
    return nullptr;
  }
  return window;
}

content::WebContents* BrowserAutomationHost::OpenInNewSurface(
    const std::string& lane,
    Profile* profile,
    const GURL& url,
    std::unique_ptr<content::WebContents> promoted,
    bool focus_tab) {
  // The surface kind and focus from Magican.grantLane (contract v1 §4.1);
  // an ungranted lane is `auto` and unfocused.
  SurfaceKind kind = SurfaceKind::kAuto;
  bool focus = false;
  if (auto it = presentations_.find(lane); it != presentations_.end()) {
    kind = it->second.surface.value_or(SurfaceKind::kAuto);
    focus = it->second.focus.value_or(false);
  }
  // Contract v1.3: a promotion inserts an existing contents instead of
  // loading `url`. The user asked to see it ("Show me"), so `focus_tab`
  // brings it and its window forward.
  auto make_params = [&](BrowserWindowInterface* window) {
    if (promoted) {
      return NavigateParams(window, std::move(promoted));
    }
    return NavigateParams(window, url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  };

  // auto / in_window: a background tab in the owner's last active normal
  // window, in a new group (automation_surface.js:158-179). `focus` is for
  // a new window only: a task tab never takes the owner's window.
  BrowserWindowInterface* owner =
      kind == SurfaceKind::kOwnWindow
          ? nullptr
          : ProfileBrowserCollection::GetForProfile(profile)
                ->FindTabbedBrowser();
  if (owner && owner->GetProfile() == profile &&
      owner->GetTabStripModel()->SupportsTabGroups()) {
    NavigateParams params = make_params(owner);
    params.tabstrip_add_types |= AddTabTypes::ADD_MAGICAN_OWNED;
    params.disposition = focus_tab ? WindowOpenDisposition::kNewForegroundTab
                                   : WindowOpenDisposition::kNewBackgroundTab;
    if (focus_tab) {
      params.window_action = NavigateParams::WindowAction::kShowWindow;
    }
    Navigate(&params);
    content::WebContents* contents = params.navigated_or_inserted_contents;
    // The tab may have landed in another window (Navigate() picks one that
    // can take tabs): the surface is where it is.
    std::optional<tab_groups::TabGroupId> group = GroupNewTab(lane, contents);
    std::optional<std::pair<BrowserWindowInterface*, int>> place =
        PlaceOf(contents);
    if (place) {
      EnsurePinnedMagicanHome(*place->first);
    }
    if (group && place) {
      surfaces_[lane] = {place->first->GetSessionID(), group,
                         /*in_owner_window=*/true};
      TagTaskGroup(lane);
      // The extension rechecked in-window tasks every 30 s
      // (background.js:849, :867).
      if (!recheck_timer_.IsRunning()) {
        recheck_timer_.Start(
            FROM_HERE, kRecheckInterval,
            base::BindRepeating(&BrowserAutomationHost::RecheckInWindowLanes,
                                base::Unretained(this)));
      }
    }
    return contents;
  }

  // own_window_group (auto, in_window): a window of its own, its tabs
  // grouped; own_window: the same without a group. It takes focus only when
  // Magician asked (Live Stage) or the user asked to see a promoted target.
  BrowserWindowInterface* window = CreateOwnWindow(profile);
  if (!window) {
    return nullptr;
  }
  NavigateParams params = make_params(window);
  params.tabstrip_add_types |= AddTabTypes::ADD_MAGICAN_OWNED;
  // The window's first tab.
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action =
      focus || focus_tab ? NavigateParams::WindowAction::kShowWindow
                         : NavigateParams::WindowAction::kShowWindowInactive;
  Navigate(&params);
  content::WebContents* contents = params.navigated_or_inserted_contents;
  if (!contents || params.browser != window) {
    // Nothing opened in the new window: it would stay hidden and empty.
    window->GetWindow()->Close();
    return contents;
  }
  EnsurePinnedMagicanHome(*window);
  LaneSurface surface;
  surface.window = window->GetSessionID();
  if (kind != SurfaceKind::kOwnWindow &&
      window->GetTabStripModel()->SupportsTabGroups()) {
    surface.group = GroupNewTab(lane, contents);
  }
  surfaces_[lane] = surface;
  TagTaskGroup(lane);
  return contents;
}

std::optional<tab_groups::TabGroupId> BrowserAutomationHost::GroupNewTab(
    const std::string& lane,
    content::WebContents* contents) {
  std::optional<std::pair<BrowserWindowInterface*, int>> place =
      PlaceOf(contents);
  if (!place) {
    return std::nullopt;
  }
  TabStripModel* strip = place->first->GetTabStripModel();
  if (!strip->SupportsTabGroups()) {
    return std::nullopt;
  }
  const tab_groups::TabGroupId group = strip->AddToNewGroup({place->second});
  // The label Magician named in Magican.grantLane, else Chat/Task
  // (contract v1 §4.1).
  strip->ChangeTabGroupVisuals(
      group, tab_groups::TabGroupVisualData(
                 GroupTitle(LabelOf(lane),
                            MarkFor(registry_.observers().GetStatus(lane))),
                 GroupColorFor(lane)));
  return group;
}

void BrowserAutomationHost::JoinLaneGroup(const std::string& lane,
                                          tabs::TabInterface* tab) {
  auto* popup_window = tab->GetBrowserWindowInterface();
  if (popup_window) {
    popup_window->GetTabStripModel()->SetMagicanTabOwnership(*tab, true);
  }
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].group ||
      tab->GetBrowserWindowInterface() != window) {
    return;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
  if (index != TabStripModel::kNoTab &&
      tab->GetGroup() != surfaces_[lane].group) {
    window->GetTabStripModel()->AddToExistingGroup({index},
                                                   *surfaces_[lane].group);
  }
}

std::optional<TabKey> BrowserAutomationHost::OwnerActiveTab(TabKey opener) {
  tabs::TabInterface* opener_tab = tabs::TabHandle(opener).Get();
  BrowserWindowInterface* window =
      opener_tab ? opener_tab->GetBrowserWindowInterface() : nullptr;
  tabs::TabInterface* active =
      window ? window->GetTabStripModel()->GetActiveTab() : nullptr;
  if (!active) {
    return std::nullopt;
  }
  const TabKey key = active->GetHandle().raw_value();
  if (registry_.LaneOf(key)) {
    return std::nullopt;
  }
  return key;
}

void BrowserAutomationHost::ReturnOwnerTab(const std::string& lane,
                                           tabs::TabInterface* popup,
                                           std::optional<TabKey> owner_tab) {
  auto surface = surfaces_.find(lane);
  if (!owner_tab || !popup->IsActivated() || surface == surfaces_.end() ||
      !surface->second.in_owner_window) {
    return;
  }
  tabs::TabInterface* owner = tabs::TabHandle(*owner_tab).Get();
  BrowserWindowInterface* window =
      owner ? owner->GetBrowserWindowInterface() : nullptr;
  if (!window || window != popup->GetBrowserWindowInterface()) {
    return;
  }
  const int index = window->GetTabStripModel()->GetIndexOfTab(owner);
  if (index != TabStripModel::kNoTab) {
    window->GetTabStripModel()->ActivateTabAt(index);
  }
}

void BrowserAutomationHost::RetitleGroup(const std::string& lane) {
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].group) {
    return;
  }
  // Only the title changes, as the extension's tabGroups.update({title})
  // did (automation_surface.js:250-258): the user's colour and collapsed
  // state stay.
  TabStripModel* strip = window->GetTabStripModel();
  const tab_groups::TabGroupId group = *surfaces_[lane].group;
  tab_groups::TabGroupVisualData visuals =
      *strip->group_model()->GetTabGroup(group)->visual_data();
  const std::u16string title =
      GroupTitle(LabelOf(lane), MarkFor(registry_.observers().GetStatus(lane)));
  if (visuals.title() == title) {
    return;
  }
  visuals.SetTitle(title);
  strip->ChangeTabGroupVisuals(group, std::move(visuals));
}

void BrowserAutomationHost::SetLanePresentation(
    const std::string& lane,
    const LanePresentation& presentation) {
  LanePresentation& stored = presentations_[lane];
  const bool relabel = presentation.label && presentation.label != stored.label;
  if (presentation.label) {
    stored.label = presentation.label;
  }
  if (presentation.surface) {
    stored.surface = presentation.surface;
  }
  if (presentation.focus) {
    stored.focus = presentation.focus;
  }
  if (presentation.teach_stage && !stored.teach_stage) {
    stored.teach_stage = presentation.teach_stage;
  }
  // A new label renames the group at once; a new surface or focus applies
  // to the next surface the lane makes (contract v1 §4.1).
  if (relabel) {
    RetitleGroup(lane);
  }
}

void BrowserAutomationHost::EndLanePresentation(const std::string& lane) {
  auto presentation = presentations_.extract(lane);
  if (!presentation || !presentation.mapped().teach_stage) {
    return;
  }
  for (TabKey key : registry_.OwnedTabs(lane)) {
    if (auto* contents = ContentsFor(key)) {
      purposes::RefreshTeachStagePurpose(*contents);
    }
  }
}

std::string BrowserAutomationHost::LabelOf(const std::string& lane) const {
  auto it = presentations_.find(lane);
  return it != presentations_.end() && it->second.label
             ? *it->second.label
             : DefaultLaneLabel(lane);
}

base::expected<TabTarget, BindRefusal> BrowserAutomationHost::BindTab(
    const std::string& lane,
    int tab_id,
    std::string_view bind_ticket) {
  // The session id chrome.tabs used, as P1-menus resolves it
  // (contextual_assist_control.cc FindTab).
  Profile* profile = AutomationProfile();
  content::WebContents* contents = nullptr;
  if (profile) {
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
      if (window->GetProfile() != profile) {
        continue;
      }
      for (tabs::TabInterface* tab : window->GetAllTabInterfaces()) {
        if (tab && tab->GetContents() &&
            sessions::SessionTabHelper::IdForTab(tab->GetContents()).id() ==
                tab_id) {
          contents = tab->GetContents();
          break;
        }
      }
      if (contents) {
        break;
      }
    }
  }
  if (!contents || !AutomatableTab(contents)) {
    return base::unexpected(BindRefusal::kNoSuchTab);
  }
  // Magician's own pages first: a magican:// page is not http either, and
  // its committed URL is the rewritten loopback one (contract v1 §4.6,
  // amendment 5a).
  const GURL& committed = contents->GetLastCommittedURL();
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  if (IsMagicianUiUrl(committed, ui_origin) ||
      IsMagicianUiUrl(contents->GetVisibleURL(), ui_origin)) {
    return base::unexpected(BindRefusal::kMagicianPage);
  }
  // http(s) only, as the extension's bind (cdp_proxy.rs:529-596).
  if (!committed.SchemeIsHTTPOrHTTPS()) {
    return base::unexpected(BindRefusal::kNotHttp);
  }
  std::optional<TabTarget> target = TargetFor(contents);
  if (!target) {
    return base::unexpected(BindRefusal::kNoSuchTab);
  }
  // Consent (contract v1 §4.6, amendment 7): a first bind needs the one-time
  // ticket the side panel minted for this tab and profile on the user's
  // click. Re-binding a tab the lane already owns (Magician's reconnect,
  // resume and recovery) needs none.
  // The ticket is for the document the tab showed at the click (C1, 1 Dec
  // 04:25): the same main-frame document, after any same-document
  // navigations.
  content::RenderFrameHost* const main_frame = contents->GetPrimaryMainFrame();
  const BindTicketDocument document{
      main_frame->GetNavigationId(),
      main_frame->GetLastCommittedOrigin().Serialize()};
  if (!registry_.IsOwned(lane, target->tab) &&
      !GetBindTicketStore().Consume(bind_ticket, tab_id, profile, document,
                                    base::TimeTicks::Now())) {
    return base::unexpected(BindRefusal::kNoTicket);
  }
  if (!registry_.Bind(lane, target->tab)) {
    return base::unexpected(BindRefusal::kOwnedByAnotherLane);
  }
  TrackOwnedTarget(lane, target->tab, contents);
  Watch(target->tab, contents);
  // Binding is the user's consent: the sites the tab already shows join the
  // lane's (cookie scope B2; contract v1 §4.6, amendment 5b).
  RecordCurrentSites(target->tab, contents);
  return *target;
}

std::optional<TabTarget> BrowserAutomationHost::BindTapeBranchSource(
    const std::string& lane,
    int window_id,
    int tab_id) {
  auto* window = GlobalBrowserCollection::GetInstance()->FindBrowserWithID(
      SessionID::FromSerializedValue(window_id));
  if (!window || window->IsDeleteScheduled() || !window->IsActive() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetProfile() != AutomationProfile() || surfaces_.contains(lane)) {
    return std::nullopt;
  }
  auto* tabs = window->GetTabStripModel();
  auto* source = tabs ? tabs->GetActiveWebContents() : nullptr;
  if (!source || source->GetController().GetPendingEntry() ||
      sessions::SessionTabHelper::IdForTab(source).id() != tab_id ||
      !AutomatableTab(source) || magican::NoAiTab(source)) {
    return std::nullopt;
  }
  const auto* frame = source->GetPrimaryMainFrame();
  const auto ticket = GetBindTicketStore().Mint(
      tab_id, window->GetProfile(),
      {frame->GetNavigationId(), frame->GetLastCommittedOrigin().Serialize()},
      base::TimeTicks::Now());
  if (ticket.empty()) {
    return std::nullopt;
  }
  auto bound = BindTab(lane, tab_id, ticket);
  if (!bound.has_value()) {
    GetBindTicketStore().Revoke(ticket);
    return std::nullopt;
  }
  surfaces_[lane] = {.window = window->GetSessionID(),
                     .group = std::nullopt,
                     .in_owner_window = true,
                     .source_window_required = true};
  return std::move(*bound);
}

void BrowserAutomationHost::ReleaseLaneSurface(
    const std::string& lane,
    const std::vector<TabKey>& tabs) {
  // keepTabs, a user-held tab and a failed close leave a tab open. An
  // offscreen target that left the lane has nobody to keep it for: it
  // closes (design §4).
  if (tabless_) {
    for (TabKey key : tabs) {
      if (tabless::IsTablessKey(key) && !registry_.LaneOf(key)) {
        tabless_->Close(key);
      }
    }
  }
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (window && surfaces_[lane].group) {
    const tab_groups::TabGroupId group = *surfaces_[lane].group;
    for (TabKey key : tabs) {
      tabs::TabInterface* tab = tabs::TabHandle(key).Get();
      if (!tab || tab->GetBrowserWindowInterface() != window ||
          tab->GetGroup() != group || tab->IsMagicanTabFinished()) {
        continue;
      }
      // Indices move as tabs leave; look each one up afresh.
      const int index = window->GetTabStripModel()->GetIndexOfTab(tab);
      if (index != TabStripModel::kNoTab) {
        window->GetTabStripModel()->RemoveFromGroup({index});
      }
    }
  }
  surfaces_.erase(lane);
}

void BrowserAutomationHost::TagTaskGroup(const std::string& lane) {
  auto* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].group) {
    return;
  }
  const LaneStatus* status = registry_.observers().GetStatus(lane);
  if (status) {
    purposes::TagTaskGroup(*window->GetTabStripModel(), *surfaces_[lane].group,
                           status->execution_id);
  }
}

void BrowserAutomationHost::OnLaneStatusChanged(const LaneStatus& status) {
  const bool finished = status.status == LaneRunStatus::kSucceeded;
  for (TabKey key : registry_.OwnedTabs(status.lane)) {
    if (auto* tab = tabs::TabHandle(key).Get()) {
      // The run's executionId keys the tab's Done edge: a late, unrelated or
      // earlier run's completion does not finish the run the tab shows.
      tab->MarkMagicanRunFinished(finished, status.execution_id);
    }
  }
  TagTaskGroup(status.lane);
  RetitleGroup(status.lane);
}

void BrowserAutomationHost::OnLaneStatusCleared(const std::string& lane) {
  RetitleGroup(lane);
}

bool BrowserAutomationHost::CloseTab(TabKey tab) {
  if (tabless::IsTablessKey(tab)) {
    // A target a reclaim is already closing counts as closed, so a control
    // closeLane that races the reclaim still reports `cleared`.
    return tabless_ && (tabless_->Close(tab) || tabless_->IsClosing(tab));
  }
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  if (!tab_interface || !AutomatableTab(tab_interface->GetContents())) {
    return false;
  }
  tab_interface->Close();
  return true;
}

std::unique_ptr<TabChannel> BrowserAutomationHost::Attach(
    const TabTarget& target,
    TabChannelClient* client) {
  const TabKey tab = target.tab;
  if (IsTabPrivate(tab)) {
    return nullptr;
  }
  std::unique_ptr<TabAttachment> attachment = TabAttachment::Create(
      content::DevToolsAgentHost::GetForId(target.target_id), client,
      base::BindOnce(&BrowserAutomationHost::OnDetached,
                     weak_factory_.GetWeakPtr(), tab));
  if (!attachment) {
    return nullptr;
  }
  if (++attached_[tab] == 1 && tabless::IsTablessKey(tab) && tabless_) {
    tabless_->SetAttached(tab, true);
  }
  if (attached_[tab] == 1) {
    // The extension probed an in-window tab right after attaching to it, its
    // focus emulation on (background.js:1547-1558). The session sends that
    // emulation in its bootstrap right after this returns, so the probe
    // waits a moment for it.
    if (std::optional<std::string> lane = registry_.LaneOf(tab)) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce(&BrowserAutomationHost::ProbeLane,
                         weak_factory_.GetWeakPtr(), *lane),
          kFirstProbeDelay);
    }
  }
  return attachment;
}

scoped_refptr<TabOutputCancellation>
BrowserAutomationHost::GetTabOutputCancellation(TabKey tab) {
  auto* contents = ContentsFor(tab);
  return contents ? magican::GetNoAiCancellation(contents) : nullptr;
}

scoped_refptr<TabOutputCancellation>
BrowserAutomationHost::GetSnapshotOutputCancellation() {
  return magican::GetNoAiSnapshotCancellation();
}

bool BrowserAutomationHost::IsTabPrivate(TabKey tab) const {
  return magican::NoAiTab(ContentsFor(tab));
}

void BrowserAutomationHost::OnNoAiTabChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (!contents || !magican::NoAiTab(contents.get())) {
    return;
  }
  ForgetPendingPopup(contents.get());
  const auto tab = KeyFor(contents.get());
  if (!tab) {
    return;
  }
  if (auto it = watchers_.find(*tab); it != watchers_.end()) {
    it->second->StopLive();
  }
  if (tab_management_) {
    tab_management_->ForgetContents(contents.get());
  }
  const auto session_id = sessions::SessionTabHelper::IdForTab(contents.get());
  if (session_id.is_valid()) {
    GetBindTicketStore().RevokeTab(session_id.id(), profile_.get());
  }
  const auto agent = content::DevToolsAgentHost::GetOrCreateFor(contents.get());
  if (!agent) {
    return;
  }
  const std::string target_id = agent->GetId();
  const auto lane = registry_.LaneOf(*tab);

  registry_.InvalidateTapeWorkActionForTab(*tab);
  registry_.DropPopupEdgesBeneath(*tab);
  registry_.DropTab(*tab);
  closed_tab_log_.NoteReleased(*tab);
  if (lane) {
    registry_.DropFillGrants(*lane);
  }
  if (wheel_controller_) {
    wheel_controller_->TabClosed(*tab);
  }

  const auto sessions = lane_sessions_;
  for (AutomationSession* session : sessions) {
    session->OnTabPrivacyEnabled(*tab, target_id,
                                 lane && session->lane() == lane);
  }
  base::DictValue params;
  params.Set("targetId", target_id);
  SendControlEvent("Magican.noAi", params);
}

void BrowserAutomationHost::OnDetached(TabKey tab) {
  // An attachment made before a promotion still names the tab-less key.
  if (auto alias = promoted_keys_.find(tab); alias != promoted_keys_.end()) {
    tab = alias->second;
  }
  auto it = attached_.find(tab);
  if (it != attached_.end() && --it->second <= 0) {
    attached_.erase(it);
    if (tabless::IsTablessKey(tab) && tabless_) {
      tabless_->SetAttached(tab, false);
    }
  }
}

BrowserWindowInterface* BrowserAutomationHost::CreateOwnWindow(
    Profile* profile) {
  if (GetBrowserWindowCreationStatusForProfile(*profile) !=
      BrowserWindowInterface::CreationStatus::kOk) {
    return nullptr;
  }
  BrowserWindowCreateParams create_params(BrowserWindowInterface::TYPE_NORMAL,
                                          *profile,
                                          /*from_user_gesture=*/false);
  // Never maximized: a maximized start would restore the saved bounds on
  // show and drop the size (widget.cc:1172-1177). windows.create with a
  // size made a normal window too.
  create_params.initial_show_state = ui::mojom::WindowShowState::kNormal;
  BrowserWindowInterface* window =
      CreateBrowserWindow(std::move(create_params));
  if (!window) {
    return nullptr;
  }
  // Only the size is the extension's (windows.create with width and height,
  // automation_surface.js:25): the browser places the window as usual, as
  // windows.create took the window sizer's default bounds, and the result
  // is kept on its display (windows_api.cc:624-633, :1007-1013). Set before
  // the window is shown.
  ui::BaseWindow* base_window = window->GetWindow();
  gfx::Rect bounds(base_window->GetBounds().origin(),
                   gfx::Size(kOwnWindowWidth, kOwnWindowHeight));
  if (display::Screen* screen = display::Screen::Get()) {
    bounds.AdjustToFit(screen->GetDisplayMatching(bounds).work_area());
  }
  base_window->SetBounds(bounds);
  return window;
}

void BrowserAutomationHost::ProbeLane(const std::string& lane) {
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !surfaces_[lane].in_owner_window || !surfaces_[lane].group) {
    return;
  }
  // One of the lane's tabs in its group with a client attached, as the
  // extension probed only attached tabs (automation_surface.js:240-244).
  // A loading page cannot be judged, so one that has loaded goes first.
  const tab_groups::TabGroupId group = *surfaces_[lane].group;
  std::optional<TabKey> chosen;
  for (TabKey key : registry_.OwnedTabs(lane)) {
    if (!IsProbeable(key, window, group)) {
      continue;
    }
    if (!tabs::TabHandle(key).Get()->GetContents()->IsLoading()) {
      chosen = key;
      break;
    }
    if (!chosen) {
      chosen = key;
    }
  }
  if (!chosen) {
    return;
  }
  ProbeRendering(
      tabs::TabHandle(*chosen).Get()->GetContents(),
      base::BindOnce(&BrowserAutomationHost::OnProbed,
                     weak_factory_.GetWeakPtr(), lane, group, *chosen));
}

bool BrowserAutomationHost::IsProbeable(TabKey key,
                                        BrowserWindowInterface* window,
                                        tab_groups::TabGroupId group) {
  tabs::TabInterface* tab = tabs::TabHandle(key).Get();
  return attached_.contains(key) && tab &&
         tab->GetBrowserWindowInterface() == window && tab->GetGroup() == group;
}

void BrowserAutomationHost::OnProbed(const std::string& lane,
                                     tab_groups::TabGroupId group,
                                     TabKey tab,
                                     RenderingProbeResult result) {
  // Only a page that answered "hidden" or drew no frame has stopped
  // rendering; anything else waits for the next check.
  if (result != RenderingProbeResult::kHidden &&
      result != RenderingProbeResult::kNoFrame) {
    return;
  }
  // The answer is about this group; the lane may have moved or started
  // another surface meanwhile.
  auto surface = surfaces_.find(lane);
  if (surface == surfaces_.end() || surface->second.group != group) {
    return;
  }
  // The probed tab must still speak for the group: still attached, still in
  // it, in the surface window.
  BrowserWindowInterface* window = LiveSurfaceWindow(lane);
  if (!window || !IsProbeable(tab, window, group)) {
    return;
  }
  MoveLaneToOwnWindow(lane);
}

void BrowserAutomationHost::RecheckInWindowLanes() {
  std::vector<std::string> lanes;
  for (const auto& [lane, surface] : surfaces_) {
    if (surface.in_owner_window) {
      lanes.push_back(lane);
    }
  }
  for (const std::string& lane : lanes) {
    ProbeLane(lane);
  }
}

void BrowserAutomationHost::MoveLaneToOwnWindow(const std::string& lane) {
  BrowserWindowInterface* from = LiveSurfaceWindow(lane);
  Profile* profile = AutomationProfile();
  if (!from || !profile || !surfaces_[lane].in_owner_window ||
      !surfaces_[lane].group) {
    return;
  }
  const tab_groups::TabGroupId group = *surfaces_[lane].group;
  const auto source = from->GetWeakPtr();
  const auto can_move_group = [&source, group](BrowserWindowInterface* target) {
    if (!source || source->IsDeleteScheduled()) {
      return false;
    }
    auto* strip = source->GetTabStripModel();
    if (!strip->group_model() ||
        !strip->group_model()->ContainsTabGroup(group)) {
      return false;
    }
    // A user can add their own tab to the group. Check every document, not
    // just the lane tab whose rendering probe requested the move.
    const auto tabs = strip->group_model()->GetTabGroup(group)->ListTabs();
    for (size_t index = tabs.start(); index < tabs.end(); ++index) {
      if (!BrowserInitState::CanTransferMagicanAppTab(
              source.get(), target, *strip->GetWebContentsAt(index))) {
        return false;
      }
    }
    return true;
  };
  if (!can_move_group(nullptr)) {
    return;
  }
  BrowserWindowInterface* to = CreateOwnWindow(profile);
  if (!to) {
    return;
  }
  // Window creation can synchronously restore a Workspace fence.
  if (!can_move_group(to)) {
    to->GetWindow()->Close();
    return;
  }
  // The whole group moves, its name and colour with it, as
  // moveSessionToOwnWindow regrouped the tabs (automation_surface.js:212-228,
  // browser_commands.cc:474-475).
  {
    base::AutoReset<bool> moving(&moving_lane_surface_, true);
    to->GetTabStripModel()->InsertDetachedTabGroupAt(
        source->GetTabStripModel()->DetachTabGroupForInsertion(group), 0);
  }
  to->GetWindow()->ShowInactive();
  surfaces_[lane] = {to->GetSessionID(), group, /*in_owner_window=*/false};
  LOG(WARNING) << "magican automation: a task moved to its own window: its "
                  "page stopped rendering in the background";
}

void BrowserAutomationHost::Watch(TabKey tab, content::WebContents* contents) {
  auto it = watchers_.find(tab);
  if (it != watchers_.end() && it->second->web_contents() == contents) {
    return;
  }
  const bool needs_document_fence =
      it != watchers_.end() && !it->second->replacement_pending();
  watchers_[tab] = std::make_unique<TabWatcher>(this, tab, contents);
  if (wheel_controller_ && contents->GetBrowserContext() == profile_.get()) {
    if (needs_document_fence) {
      wheel_controller_->TabDocumentChanged(tab, /*replaced_contents=*/true);
    }
    wheel_controller_->TabAvailable(tab);
  }
}

void BrowserAutomationHost::OnPopupOpened(
    TabKey opener,
    content::RenderFrameHost* source_frame,
    content::WebContents* popup) {
  if (!popup || (tabs::TabInterface::MaybeGetFromContents(popup) &&
                 !chrome::TakeNewRendererOpenedTab(
                     source_frame ? content::WebContents::FromRenderFrameHost(
                                        source_frame)
                                  : nullptr,
                     *popup))) {
    return;
  }
  // X1 C-2: a lane never takes a window in another jar than its opener's.
  // A lane-slot page's window in another jar (a suppressed opener gets a
  // fresh default SiteInstance) would load with the user's own cookies: it
  // never loads.
  if (content::WebContents* opener_contents = ContentsFor(opener);
      opener_contents && PartitionOf(popup) != PartitionOf(opener_contents)) {
    if (magican::automation::InLanePartition(opener_contents)) {
      BlockLaneEscapedPopup(popup);
    }
    return;
  }
  const auto lane = registry_.LaneOf(opener);
  const bool cleanup_enabled = LatePopupCleanupEnabled();
  const bool open_run =
      lane && registry_.RunIsOpen(*lane) && !noted_lane_ends_.contains(*lane);
  scoped_refptr<PopupLineage> lineage;
  if (cleanup_enabled) {
    const auto watcher = watchers_.find(opener);
    if (watcher != watchers_.end()) {
      auto& watched = *watcher->second;
      const auto& ended = watched.lineage();
      const bool primary =
          FromPrimaryPage(watched.web_contents(), source_frame);
      if (!open_run && ended && !ended->deadline.is_null()) {
        if (primary &&
            ended->opener_document.AsRenderFrameHostIfValid() ==
                watched.web_contents()->GetPrimaryMainFrame() &&
            ended->OpenForCleanup(popup_clock_->NowTicks()) &&
            FindPendingPopup(popup) == pending_popups_.end()) {
          auto& candidate = pending_popups_.emplace_back(
              std::make_unique<PendingPopupWatcher>(this, opener, std::nullopt,
                                                    popup, ended->lane, ended,
                                                    /*observed_sequence=*/0,
                                                    std::string(),
                                                    /*late_only=*/true));
          ScheduleLatePopupClose(*candidate);
        }
        return;
      }
      if (primary && open_run) {
        lineage = watched.LineageFor(*lane);
      }
    }
  }
  if (!lane || (cleanup_enabled && !open_run)) {
    return;
  }
  tabs::TabInterface* popup_tab = AutomatableTab(popup);
  if (!popup_tab) {
    // window.open: not in a tab strip yet. Claim it once it is. The
    // sequence and the opener's target id are the ones observed now, so a
    // claim that waits for the tab does not move past a later hello, and
    // does not adopt a contents swap of the opener.
    if (FindPendingPopup(popup) == pending_popups_.end()) {
      const uint64_t observed = registry_.ReservePopupSequence();
      std::string opener_id;
      if (std::optional<std::string> id = TargetIdFor(opener)) {
        opener_id = std::move(*id);
      }
      // Not inserted yet, so the owner's tab is still the active one.
      pending_popups_.push_back(std::make_unique<PendingPopupWatcher>(
          this, opener, OwnerActiveTab(opener), popup,
          cleanup_enabled ? *lane : std::string(), std::move(lineage),
          observed, std::move(opener_id)));
    }
    return;
  }
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  std::string popup_id;
  if (scoped_refptr<content::DevToolsAgentHost> popup_agent =
          content::DevToolsAgentHost::GetOrCreateFor(popup)) {
    popup_id = popup_agent->GetId();
  }
  std::string opener_id;
  if (std::optional<std::string> id = TargetIdFor(opener)) {
    opener_id = std::move(*id);
  }
  if (std::optional<std::string> claimed_lane =
          registry_.ClaimPopup(opener, popup_key, popup_id, opener_id)) {
    NoteLanePartitionTab(popup_key, popup);
    TrackOwnedTarget(*claimed_lane, popup_key, popup);
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
    JoinLaneGroup(*claimed_lane, popup_tab);
  }
}

void BrowserAutomationHost::TrackNestedPopup(const PendingPopupWatcher& opener,
                                             content::WebContents* popup) {
  if (!popup ||
      (tabs::TabInterface::MaybeGetFromContents(popup) &&
       !chrome::TakeNewRendererOpenedTab(opener.web_contents(), *popup))) {
    return;
  }
  const auto& lineage = opener.lineage();
  if ((!lineage->deadline.is_null() &&
       !lineage->OpenForCleanup(popup_clock_->NowTicks())) ||
      FindPendingPopup(popup) != pending_popups_.end()) {
    return;
  }
  auto& candidate =
      pending_popups_.emplace_back(std::make_unique<PendingPopupWatcher>(
          this, opener.opener(), std::nullopt, popup, lineage->lane, lineage,
          /*observed_sequence=*/0, std::string(), /*late_only=*/true));
  ScheduleLatePopupClose(*candidate);
}

void BrowserAutomationHost::ScheduleLatePopupClose(
    PendingPopupWatcher& watched) {
  auto* contents = watched.web_contents();
  if (!watched.lineage() ||
      !watched.lineage()->OpenForCleanup(popup_clock_->NowTicks()) ||
      !PlaceOf(contents)) {
    return;
  }
  auto* tab = AutomatableTab(contents);
  if (tab) {
    watched.RememberInsertionGroup(tab->GetGroup());
  }
  if (tab && watched.TakeCloseTask()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&BrowserAutomationHost::CloseLatePopup,
                       weak_factory_.GetWeakPtr(), contents->GetWeakPtr(),
                       tab->GetHandle().raw_value()));
  }
}

void BrowserAutomationHost::CloseLatePopup(
    base::WeakPtr<content::WebContents> contents,
    TabKey tab_key) {
  if (!contents || !LatePopupCleanupEnabled()) {
    return;
  }
  auto it = FindPendingPopup(contents.get());
  if (it == pending_popups_.end()) {
    return;
  }
  auto* tab = AutomatableTab(contents.get());
  if (!(*it)->lineage() ||
      !(*it)->lineage()->OpenForCleanup(popup_clock_->NowTicks()) || !tab ||
      tab->GetHandle().raw_value() != tab_key || !PlaceOf(contents.get()) ||
      registry_.LaneOf(tab_key) || tab->IsPinned() || tab->GetSplit() ||
      !(*it)->IsStableGroup(tab->GetGroup())) {
    // A transient placement conflict retires only this candidate.
    pending_popups_.erase(it);
    return;
  }
  // UI close honors beforeunload. A posted attempt is never retried.
  CloseTab(tab_key);
}

void BrowserAutomationHost::ExpireLatePopups() {
  const base::TimeTicks now = popup_clock_->NowTicks();
  for (auto& entry : watchers_) {
    entry.second->ExpireLineage(now);
  }
  std::erase_if(pending_popups_, [&](const auto& popup) {
    const auto& lineage = popup->lineage();
    return lineage && !lineage->deadline.is_null() && now >= lineage->deadline;
  });
}

void BrowserAutomationHost::VetoPopupCleanup(content::WebContents* contents) {
  if (!contents) {
    return;
  }
  auto it = FindPendingPopup(contents);
  if (it != pending_popups_.end()) {
    (*it)->VetoCleanup();
  }
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(contents)) {
    auto watcher = watchers_.find(tab->GetHandle().raw_value());
    if (watcher != watchers_.end() &&
        watcher->second->web_contents() == contents) {
      watcher->second->VetoCleanup();
    }
  }
}

void BrowserAutomationHost::NoteLaneEnd(const std::string& lane,
                                        bool keep_tabs,
                                        const std::vector<TabKey>& roots) {
  if (!LatePopupCleanupEnabled() || !registry_.RunIsOpen(lane) ||
      !noted_lane_ends_.insert(lane).second) {
    return;
  }

  const base::TimeTicks now = popup_clock_->NowTicks();
  const base::TimeTicks deadline = now + kLatePopupWindow;
  auto surface = surfaces_.find(lane);
  const auto lane_group =
      surface == surfaces_.end() ? std::nullopt : surface->second.group;
  for (auto& [key, watcher] : watchers_) {
    auto* contents = watcher->web_contents();
    auto* tab = tabs::TabHandle(key).Get();
    if (!keep_tabs && std::ranges::contains(roots, key) && tab &&
        tab->GetContents() == contents) {
      if (auto lineage = watcher->LineageFor(lane);
          lineage && lineage->deadline.is_null()) {
        lineage->deadline = deadline;
        lineage->lane_group = lane_group;
      }
    } else {
      watcher->ForgetLineage(lane);
    }
  }
  std::erase_if(pending_popups_, [&](const auto& popup) {
    return popup->lane() == lane &&
           (!popup->lineage() || !popup->lineage()->OpenForCleanup(now));
  });
  for (const auto& popup : pending_popups_) {
    if (popup->lane() == lane) {
      ScheduleLatePopupClose(*popup);
    }
  }

  if (!keep_tabs && !roots.empty()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&BrowserAutomationHost::ExpireLatePopups,
                       weak_factory_.GetWeakPtr()),
        kLatePopupWindow);
  }
}

void BrowserAutomationHost::OnLaneRunOpened(const std::string& lane) {
  noted_lane_ends_.erase(lane);
  if (!LatePopupCleanupEnabled()) {
    return;
  }
  for (auto& entry : watchers_) {
    entry.second->ForgetLineage(lane);
  }
  std::erase_if(pending_popups_,
                [&](const auto& popup) { return popup->lane() == lane; });
}

bool BrowserAutomationHost::ShouldTrackBrowser(
    BrowserWindowInterface* browser) {
  return browser->GetProfile() == AutomationProfile();
}

void BrowserAutomationHost::OnTabStripModelChanged(
    TabStripModel* model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (moving_lane_surface_) {
    return;
  }
  if (selection.reason & TabStripModelObserver::CHANGE_REASON_USER_GESTURE) {
    VetoPopupCleanup(selection.new_contents);
  }
  if (change.type() == TabStripModelChange::kInserted) {
    for (const auto& entry : change.GetInsert()->contents) {
      auto it = FindPendingPopup(entry.contents);
      if (it != pending_popups_.end()) {
        if (auto* tab =
                tabs::TabInterface::MaybeGetFromContents(entry.contents)) {
          (*it)->RememberInsertionGroup(tab->GetGroup());
        }
        ScheduleLatePopupClose(**it);
      }
    }
  } else if (change.type() == TabStripModelChange::kRemoved) {
    for (const auto& entry : change.GetRemove()->contents) {
      if (entry.tab_detach_reason ==
          tabs::TabInterface::DetachReason::kInsertIntoOtherWindow) {
        VetoPopupCleanup(entry.contents);
      }
    }
  } else if (change.type() == TabStripModelChange::kMoved) {
    auto it = FindPendingPopup(change.GetMove()->contents);
    if (it != pending_popups_.end() && (*it)->lineage() &&
        !(*it)->lineage()->deadline.is_null()) {
      (*it)->VetoCleanup();
    }
  } else if (change.type() == TabStripModelChange::kReplaced) {
    VetoPopupCleanup(change.GetReplace()->old_contents);
  }
}

void BrowserAutomationHost::TabGroupedStateChanged(
    TabStripModel* model,
    std::optional<tab_groups::TabGroupId> old_group,
    std::optional<tab_groups::TabGroupId> new_group,
    tabs::TabInterface* tab,
    int index) {
  if (moving_lane_surface_ || !tab) {
    return;
  }
  auto pending = FindPendingPopup(tab->GetContents());
  if (pending != pending_popups_.end()) {
    (*pending)->VetoChangedGroup(new_group);
  }
}

void BrowserAutomationHost::TryClaimPendingPopup(
    content::WebContents* popup) {
  auto it = FindPendingPopup(popup);
  if (it == pending_popups_.end()) {
    return;
  }
  tabs::TabInterface* popup_tab = AutomatableTab(popup);
  if (!popup_tab) {
    return;
  }
  if ((*it)->lineage() && !(*it)->lineage()->deadline.is_null()) {
    ScheduleLatePopupClose(**it);
    return;
  }
  if ((*it)->late_only()) {
    return;
  }
  const TabKey opener = (*it)->opener();
  const std::optional<TabKey> owner_tab = (*it)->owner_tab();
  const uint64_t observed = (*it)->observed_sequence();
  const std::string opener_id = (*it)->opener_target_id();
  const bool can_claim =
      (*it)->lane().empty() ||
      (!(*it)->user_touched() && registry_.RunIsOpen((*it)->lane()) &&
       !noted_lane_ends_.contains((*it)->lane()) &&
       registry_.IsOwned((*it)->lane(), opener));
  // Deletes the watcher, which may be the caller.
  pending_popups_.erase(it);
  // X1 C-2: the opener's jar, checked again at the deferred claim.
  content::WebContents* opener_contents = ContentsFor(opener);
  if (!can_claim || !opener_contents ||
      PartitionOf(popup) != PartitionOf(opener_contents)) {
    return;
  }
  const TabKey popup_key = popup_tab->GetHandle().raw_value();
  std::string popup_id;
  if (scoped_refptr<content::DevToolsAgentHost> popup_agent =
          content::DevToolsAgentHost::GetOrCreateFor(popup)) {
    popup_id = popup_agent->GetId();
  }
  if (std::optional<std::string> lane = registry_.ClaimPopup(
          opener, popup_key, popup_id, opener_id, observed)) {
    NoteLanePartitionTab(popup_key, popup);
    TrackOwnedTarget(*lane, popup_key, popup);
    Watch(popup_key, popup);
    RecordCurrentSites(popup_key, popup);
    JoinLaneGroup(*lane, popup_tab);
    ReturnOwnerTab(*lane, popup_tab, owner_tab);
  }
}

void BrowserAutomationHost::ForgetPendingPopup(content::WebContents* popup) {
  auto it = FindPendingPopup(popup);
  if (it != pending_popups_.end()) {
    pending_popups_.erase(it);
  }
}

std::vector<std::unique_ptr<BrowserAutomationHost::PendingPopupWatcher>>::
    iterator
    BrowserAutomationHost::FindPendingPopup(content::WebContents* popup) {
  return std::ranges::find_if(
      pending_popups_,
      [popup](const std::unique_ptr<PendingPopupWatcher>& watcher) {
        return watcher->web_contents() == popup;
      });
}

void BrowserAutomationHost::OnNavigationCommitted(TabKey tab, const GURL& url) {
  page_payment_blocked_tabs_.erase(tab);
  std::erase_if(prepared_page_payments_, [tab](const auto& payment) {
    return payment.second.tab == tab;
  });
  registry_.InvalidateTapeWorkActionForTab(tab);
  if (IsTabPrivate(tab)) {
    return;
  }
  if (std::optional<std::string> site = SiteForUrl(url)) {
    registry_.AddSite(tab, std::move(*site));
  }
}

void BrowserAutomationHost::RecordCurrentSites(TabKey tab,
                                               content::WebContents* contents) {
  // The page on screen only: WebContents::ForEachRenderFrameHost also visits
  // back/forward-cached and prerendered pages, which the user is not showing
  // (contract v1 §4.6).
  contents->GetPrimaryMainFrame()->ForEachRenderFrameHost(
      [this, tab](content::RenderFrameHost* rfh) {
        OnNavigationCommitted(tab, rfh->GetLastCommittedURL());
      });
}

void BrowserAutomationHost::OnContentsDestroyed(TabKey tab,
                                                bool replacement_pending) {
  page_payment_blocked_tabs_.erase(tab);
  std::erase_if(prepared_page_payments_, [tab](const auto& payment) {
    return payment.second.tab == tab;
  });
  registry_.InvalidateTapeWorkActionForTab(tab);
  watchers_.erase(tab);
  if (replacement_pending) {
    return;
  }
  if (wheel_controller_) {
    wheel_controller_->TabDocumentChanged(tab, /*replaced_contents=*/true);
  }
  // A discarded or replaced tab keeps its handle with new contents; only a
  // tab that is really gone loses its ownership (O7). Check once the swap
  // has finished.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&BrowserAutomationHost::CheckTabAfterContentsDestroyed,
                     weak_factory_.GetWeakPtr(), tab));
}

void BrowserAutomationHost::CheckTabAfterContentsDestroyed(TabKey tab) {
  tabs::TabInterface* tab_interface =
      tabless::IsTablessKey(tab) ? nullptr : tabs::TabHandle(tab).Get();
  if (tab_interface && tab_interface->GetContents() &&
      lane_partition_tabs_.contains(tab) &&
      !magican::automation::InLanePartition(tab_interface->GetContents())) {
    // X1 C-2: a lane tab's contents was replaced by one in another jar (a
    // discard reload makes a default-partition contents). The lane must
    // not keep it: the handle stays the user's, and the lane's id closes.
    lane_partition_tabs_.erase(tab);
    closed_tab_log_.NoteHandleClosed(tab, base::TimeTicks::Now());
    registry_.DropTab(tab);
    if (wheel_controller_) {
      wheel_controller_->TabClosed(tab);
    }
    return;
  }
  if (tab_interface && tab_interface->GetContents()) {
    content::WebContents* contents = tab_interface->GetContents();
    // The handle survived and the contents did not. The document that
    // opened the popups under this handle is gone, so those edges end.
    // This handle's own edge keeps the target id it was claimed under.
    registry_.DropPopupEdgesBeneath(tab);
    Watch(tab, contents);
    // A contents swap keeps the handle. The new id is tracked and the
    // previous id is not closed.
    if (scoped_refptr<content::DevToolsAgentHost> agent =
            content::DevToolsAgentHost::GetOrCreateFor(contents)) {
      closed_tab_log_.NoteLiveId(tab, agent->GetId(), base::TimeTicks::Now());
    }
    return;
  }
  lane_partition_tabs_.erase(tab);
  // The handle is gone. Close every id that was live on it. DropTab is not
  // itself the close record: the lane may already have released the tab.
  closed_tab_log_.NoteHandleClosed(tab, base::TimeTicks::Now());
  registry_.DropTab(tab);
  if (wheel_controller_) {
    wheel_controller_->TabClosed(tab);
  }
}

std::vector<TabTarget> BrowserAutomationHost::ListUnattachableOwned(
    const std::string& lane) {
  std::vector<TabTarget> hidden;
  for (TabKey key : registry_.OwnedTabs(lane)) {
    content::WebContents* contents = ContentsFor(key);
    if (!contents || magican::NoAiTab(contents)) {
      continue;
    }
    const GURL url = contents->GetLastCommittedURL();
    if (MayAttachToURL(url, /*is_webui=*/contents->GetWebUI() != nullptr)) {
      continue;
    }
    scoped_refptr<content::DevToolsAgentHost> agent =
        content::DevToolsAgentHost::GetOrCreateFor(contents);
    if (!agent) {
      continue;
    }
    TabTarget target;
    target.target_id = agent->GetId();
    target.tab = key;
    target.url = url.spec();
    target.title = base::UTF16ToUTF8(contents->GetTitle());
    hidden.push_back(std::move(target));
  }
  return hidden;
}

ClosedTabLog& BrowserAutomationHost::closed_tab_log() {
  return closed_tab_log_;
}

void BrowserAutomationHost::TrackOwnedTarget(const std::string& lane,
                                             TabKey tab,
                                             content::WebContents* contents) {
  if (!contents) {
    return;
  }
  scoped_refptr<content::DevToolsAgentHost> agent =
      content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!agent) {
    return;
  }
  closed_tab_log_.NoteTracked(
      lane, tab, agent->GetId(), base::TimeTicks::Now(),
      [this](const std::string& named) {
        ClosedTabLog::Clock clock;
        clock.run_is_open = registry_.RunIsOpen(named);
        clock.live_connections = registry_.LiveConnections(named);
        return clock;
      });
}

std::optional<TabKey> BrowserAutomationHost::KeyFor(
    content::WebContents* contents) const {
  if (!contents || !profile_ ||
      Profile::FromBrowserContext(contents->GetBrowserContext()) !=
          profile_.get()) {
    return std::nullopt;
  }
  if (tabless_) {
    if (std::optional<TabKey> key = tabless_->KeyOf(contents)) {
      return key;
    }
  }
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  if (!tab || tab->GetContents() != contents) {
    return std::nullopt;
  }
  return tab->GetHandle().raw_value();
}

void BrowserAutomationHost::OnLaneTabContentsReplacing(
    TabKey tab,
    content::WebContents* new_contents) {
  if (!lane_partition_tabs_.contains(tab) ||
      magican::automation::InLanePartition(new_contents)) {
    return;
  }
  // X1 C-2 R2: a lane-slot tab is being swapped to contents in another jar
  // (a discard makes a default-partition replacement that would reload the
  // lane's URL with the user's cookies). Synchronously, before the swap
  // completes:
  // - every load in the replacement is cancelled (the lane throttle);
  // - the lane loses the handle, so discovery, attach and dispatch refuse
  //   it from now on, ahead of any queued client request.
  BlockLaneEscapedPopup(new_contents);
  // X1 I-5: the replacement carries the lane tab's copied history; neither
  // session restore nor tab restore may record it.
  sessions::ExcludeFromSessionPersistence(new_contents);
  lane_partition_tabs_.erase(tab);
  closed_tab_log_.NoteHandleClosed(tab, base::TimeTicks::Now());
  registry_.DropTab(tab);
  if (wheel_controller_) {
    wheel_controller_->TabClosed(tab);
  }
}

void BrowserAutomationHost::NoteLanePartitionTab(
    TabKey tab,
    content::WebContents* contents) {
  if (!tabless::IsTablessKey(tab) &&
      magican::automation::InLanePartition(contents)) {
    lane_partition_tabs_.insert(tab);
  }
}

content::WebContents* BrowserAutomationHost::ContentsFor(TabKey tab) const {
  if (tabless::IsTablessKey(tab)) {
    return tabless_ ? tabless_->Contents(tab) : nullptr;
  }
  tabs::TabInterface* tab_interface = tabs::TabHandle(tab).Get();
  return tab_interface ? tab_interface->GetContents() : nullptr;
}

// The session (core, no browser deps) refuses with the policy's copy.
static_assert(std::string_view(kHeadlessNoWindowRefusal) ==
              tabless::kNoWindowRefusal);

bool BrowserAutomationHost::TablessAvailable() const {
  return tabless_ && profile_;
}

AutomationHost::TablessGrant BrowserAutomationHost::GrantTablessLane(
    const std::string& lane) {
  if (!tabless_ || !AutomationProfile()) {
    return TablessGrant::kUnavailable;
  }
  return tabless_->GrantLane(lane);
}

bool BrowserAutomationHost::IsTablessLane(const std::string& lane) const {
  return tabless_ && tabless_->IsTablessLane(lane);
}

void BrowserAutomationHost::EndTablessLane(const std::string& lane) {
  if (tabless_) {
    tabless_->EndLane(lane);
  }
}

base::expected<TabTarget, AutomationHost::TablessCreateError>
BrowserAutomationHost::CreateTablessTarget(const std::string& lane,
                                           const std::string& url,
                                           gfx::Size size) {
  if (!tabless_) {
    return base::unexpected(TablessCreateError::kUnavailable);
  }
  base::expected<TabKey, TablessCreateError> key =
      tabless_->Create(lane, GURL(url), size);
  if (!key.has_value()) {
    return base::unexpected(key.error());
  }
  std::optional<TabTarget> target = TargetFor(tabless_->Contents(*key));
  if (!target) {
    tabless_->Close(*key);
    return base::unexpected(TablessCreateError::kUnavailable);
  }
  return std::move(*target);
}

base::expected<TabTarget, std::string> BrowserAutomationHost::PromoteTarget(
    const std::string& lane,
    std::string_view target_id,
    bool focus) {
  // C1, 3 Dec 17:55 (part (b)): a headless browser has nowhere to show it.
  if (IsHeadlessBrowser()) {
    return base::unexpected(std::string(kHeadlessNoWindowRefusal));
  }
  if (!tabless_) {
    return base::unexpected(std::string("tab-less lanes are unavailable"));
  }
  if (!registry_.RunIsOpen(lane)) {
    return base::unexpected(std::string("the lane's run is not open"));
  }
  scoped_refptr<content::DevToolsAgentHost> agent =
      content::DevToolsAgentHost::GetForId(std::string(target_id));
  content::WebContents* contents = agent ? agent->GetWebContents() : nullptr;
  const std::optional<TabKey> from =
      contents ? tabless_->KeyOf(contents) : std::nullopt;
  if (!from || !registry_.IsOwned(lane, *from)) {
    return base::unexpected(
        std::string("not a tab-less target of this lane"));
  }
  Profile* profile = AutomationProfile();
  if (!profile) {
    return base::unexpected(std::string("the browser window is unavailable"));
  }
  // The same WebContents moves into a tab, so its DevTools target, its id
  // and every attached client survive. Only the browser-side key changes.
  std::unique_ptr<content::WebContents> owned =
      tabless_->TakeForPromotion(*from);
  if (!owned) {
    return base::unexpected(
        std::string("not a tab-less target of this lane"));
  }
  const std::string id = agent->GetId();
  content::WebContents* inserted;
  if (BrowserWindowInterface* window = LiveSurfaceWindow(lane)) {
    // A surface an earlier promotion made: join its group.
    NavigateParams params(window, std::move(owned));
    params.tabstrip_add_types |= AddTabTypes::ADD_MAGICAN_OWNED;
    params.disposition = focus ? WindowOpenDisposition::kNewForegroundTab
                               : WindowOpenDisposition::kNewBackgroundTab;
    params.group = surfaces_[lane].group;
    if (focus) {
      params.window_action = NavigateParams::WindowAction::kShowWindow;
    }
    Navigate(&params);
    inserted = params.navigated_or_inserted_contents;
  } else {
    inserted = OpenInNewSurface(lane, profile, GURL(), std::move(owned), focus);
  }
  tabs::TabInterface* tab =
      inserted ? tabs::TabInterface::MaybeGetFromContents(inserted) : nullptr;
  if (!tab || inserted != contents) {
    // The contents did not reach a tab strip and was destroyed with the
    // params: its watcher drops the target as closed.
    return base::unexpected(std::string("the browser window is unavailable"));
  }
  const TabKey to = tab->GetHandle().raw_value();
  // Order: the key's watcher first, so the registry's observers (the Wheel
  // among them) find the tab's live contents, then the registry, then the
  // clients and the closed-tab log.
  watchers_.erase(*from);
  if (auto attached = attached_.extract(*from)) {
    attached.key() = to;
    attached_.insert(std::move(attached));
  }
  Watch(to, inserted);
  if (!registry_.Rekey(*from, to)) {
    return base::unexpected(std::string("the browser window is unavailable"));
  }
  promoted_keys_[*from] = to;
  NoteLanePartitionTab(to, inserted);
  // The Wheel forgets the offscreen key: a reservation pinned to it fails,
  // and the tab starts from its own revision.
  if (wheel_controller_) {
    wheel_controller_->TabClosed(*from);
  }
  for (AutomationSession* session : lane_sessions_) {
    session->OnTabRekeyed(*from, to);
  }
  TrackOwnedTarget(lane, to, inserted);
  TagTaskGroup(lane);
  RetitleGroup(lane);
  TabTarget target;
  target.target_id = id;
  target.tab = to;
  target.url = inserted->GetLastCommittedURL().spec();
  target.title = base::UTF16ToUTF8(inserted->GetTitle());
  return target;
}

void BrowserAutomationHost::HandOffPresentationTab(TabKey key) {
  auto* tab = tabs::TabHandle(key).Get();
  if (auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr) {
    window->GetTabStripModel()->SetMagicanTabOwnership(*tab, false);
  }
}

bool BrowserAutomationHost::LatestInputWasUser(
    content::WebContents* initiator) const {
  const std::optional<TabKey> key = KeyFor(initiator);
  if (!key) {
    return false;
  }
  auto watcher = watchers_.find(*key);
  return watcher != watchers_.end() &&
         watcher->second->web_contents() == initiator &&
         watcher->second->LatestInputWasUser();
}

bool BrowserAutomationHost::InLanePartition(TabKey tab) const {
  return magican::automation::InLanePartition(ContentsFor(tab));
}

base::ListValue BrowserAutomationHost::ListTablessTargets() {
  return tabless_ ? tabless_->List() : base::ListValue();
}

void BrowserAutomationHost::OnTablessPopup(TabKey opener,
                                           TabKey key,
                                           content::WebContents* contents) {
  std::string popup_id;
  if (scoped_refptr<content::DevToolsAgentHost> popup_agent =
          content::DevToolsAgentHost::GetOrCreateFor(contents)) {
    popup_id = popup_agent->GetId();
  }
  std::string opener_id;
  if (std::optional<std::string> id = TargetIdFor(opener)) {
    opener_id = std::move(*id);
  }
  if (std::optional<std::string> lane =
          registry_.ClaimPopup(opener, key, popup_id, opener_id)) {
    TrackOwnedTarget(*lane, key, contents);
    Watch(key, contents);
    RecordCurrentSites(key, contents);
    return;
  }
  tabless_->Close(key);
}

void BrowserAutomationHost::OnLaneRevoked(const std::string& lane) {
  for (TabKey tab : registry_.OwnedTabs(lane)) {
    StopLiveObservation(tab);
  }
  // D6: a revoked tab-less lane is reclaimed after the grace unless Magician
  // grants it again. An isolated visible lane's window closes and its slot
  // drains now (v1.3.1); the store closes its tabs on a task. Other visible
  // lanes are unchanged: revoke closes no tab.
  if (tabless_) {
    tabless_->OnLaneRevoked(lane);
  }
}

bool BrowserAutomationHost::IsolatedVisibleAvailable() const {
  // A headless browser has no window to show the lane in (v1.3.1).
  return TablessAvailable() && !IsHeadlessBrowser();
}

bool BrowserAutomationHost::IsHeadless() const {
  return IsHeadlessBrowser();
}

AutomationHost::TablessGrant BrowserAutomationHost::GrantIsolatedLane(
    const std::string& lane) {
  if (!tabless_ || !AutomationProfile() || IsHeadlessBrowser()) {
    return TablessGrant::kUnavailable;
  }
  return tabless_->GrantIsolatedLane(lane);
}

bool BrowserAutomationHost::IsIsolatedLane(const std::string& lane) const {
  return tabless_ && tabless_->IsIsolatedLane(lane);
}

content::WebContents* BrowserAutomationHost::CreateIsolatedTab(
    const std::string& lane,
    Profile* profile,
    const GURL& url) {
  std::unique_ptr<content::WebContents> owned =
      tabless_->CreateIsolatedContents(lane, url);
  if (!owned) {
    return nullptr;
  }
  content::WebContents* const created = owned.get();
  // The lane's window is its own, whatever the grant's presentation says.
  presentations_[lane].surface = SurfaceKind::kOwnWindow;
  content::WebContents* inserted;
  if (BrowserWindowInterface* window = LiveSurfaceWindow(lane)) {
    NavigateParams params(window, std::move(owned));
    params.disposition = WindowOpenDisposition::kNewBackgroundTab;
    params.tabstrip_add_types |= AddTabTypes::ADD_MAGICAN_OWNED;
    params.group = surfaces_[lane].group;
    Navigate(&params);
    inserted = params.navigated_or_inserted_contents;
  } else {
    // The lane's first target, or the user closed its window: a new one.
    inserted = OpenInNewSurface(lane, profile, GURL(), std::move(owned),
                                /*focus_tab=*/false);
  }
  // A contents that did not reach a tab strip was destroyed with the
  // params; its slot use went with it.
  if (!inserted || inserted != created ||
      !tabs::TabInterface::MaybeGetFromContents(inserted)) {
    return nullptr;
  }
  content::NavigationController::LoadURLParams load(url);
  load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  inserted->GetController().LoadURLWithParams(load);
  return inserted;
}

void BrowserAutomationHost::CloseTabsInPartition(
    content::StoragePartition* partition,
    const std::string& lane,
    int slot,
    uint64_t generation) {
  Profile* profile = AutomationProfile();
  if (!partition || !profile) {
    return;
  }
  // Collected first: closing a tab changes the strips being walked.
  std::vector<tabs::TabHandle> to_close;
  std::vector<tabs::TabHandle> kept;
  const std::optional<bool> ended_keep_tabs =
      registry_.EndedRunKeepTabs(lane);
  for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
    if (window->GetProfile() != profile) {
      continue;
    }
    for (tabs::TabInterface* tab : window->GetAllTabInterfaces()) {
      if (!tab || PartitionOf(tab->GetContents()) != partition) {
        continue;
      }
      const TabKey key = tab->GetHandle().raw_value();
      const bool keeps = tabless::KeptThroughClose(
          KeepWheelHeldTab(key), registry_.LaneOf(key) == lane,
          ended_keep_tabs);
      (keeps ? kept : to_close).push_back(tab->GetHandle());
    }
  }
  // The lane's own tabs close now, past any beforeunload: a page that
  // cancels its close would otherwise pin the slot (X1 T5 r1 I-3).
  for (const tabs::TabHandle& handle : to_close) {
    if (tabs::TabInterface* tab = handle.Get()) {
      ForceCloseTab(tab);
    }
  }
  // C1, 4 Dec 05:50: a tab the user keeps shows why it is going, then goes
  // after the fixed delay. The lane's run has already ended; only these
  // tabs (and so their window) linger, and the slot drains until they are
  // gone. A tab already waiting is not noticed twice.
  const base::TimeTicks now = base::TimeTicks::Now();
  for (const tabs::TabHandle& handle : kept) {
    tabs::TabInterface* tab = handle.Get();
    if (!tab || !tab->GetContents() ||
        !close_notices_.Add(handle.raw_value(), now)) {
      continue;
    }
    notice_targets_.insert_or_assign(
        handle.raw_value(),
        NoticeTarget(tab->GetContents()->GetWeakPtr(), partition->GetConfig(),
                     slot, generation));
    if (infobars::ContentInfoBarManager* manager =
            infobars::ContentInfoBarManager::FromWebContents(
                tab->GetContents())) {
      CreateSimpleAlertInfoBar(
          manager,
          infobars::InfoBarDelegate::MAGICAN_LANE_CLOSING_INFOBAR_DELEGATE,
          /*vector_icon=*/nullptr,
          base::UTF8ToUTF16(tabless::kCloseNoticeText),
          /*auto_expire=*/false, /*should_animate=*/false);
    }
  }
  if (std::optional<base::TimeTicks> next = close_notices_.NextDeadline()) {
    close_notice_timer_.Start(
        FROM_HERE, std::max(*next - now, base::TimeDelta()),
        base::BindOnce(&BrowserAutomationHost::CloseNoticedTabs,
                       base::Unretained(this)));
  }
}

void BrowserAutomationHost::CloseNoticedTabs() {
  const base::TimeTicks now = base::TimeTicks::Now();
  // The drains whose notices came due, each with its partition.
  std::vector<NoticeTarget> retiring;
  for (TabKey key : close_notices_.TakeDue(now)) {
    auto node = notice_targets_.extract(key);
    if (node.empty()) {
      continue;
    }
    const NoticeTarget target = node.mapped();
    const bool current_drain =
        tabless_ && tabless_->IsCurrentDrain(target.slot, target.generation);
    if (current_drain &&
        std::ranges::none_of(retiring, [&target](const NoticeTarget& item) {
          return item.slot == target.slot &&
                 item.generation == target.generation;
        })) {
      retiring.push_back(target);
    }
    tabs::TabInterface* tab = tabs::TabHandle(key).Get();
    content::WebContents* current = tab ? tab->GetContents() : nullptr;
    content::StoragePartition* partition = PartitionOf(current);
    switch (tabless::DecideNoticeDelivery(
        current_drain, current != nullptr,
        current && current == target.contents.get(),
        partition && partition->GetConfig() == target.partition)) {
      case tabless::NoticeDelivery::kClose:
        ForceCloseTab(tab);
        break;
      case tabless::NoticeDelivery::kStaleDrain:
        // The slot was wiped and reserved again since: a later run's tabs
        // are never touched by this notice (X1 T5 r2 I-3).
      case tabless::NoticeDelivery::kGone:
        // The user closed it, or its window, during the delay: nothing to
        // close twice; its slot use went with it.
      case tabless::NoticeDelivery::kSwapped:
        // A discard replaced the noticed contents: the replacement is not
        // the lane's (the swap guard already dropped it from the lane).
      case tabless::NoticeDelivery::kForeignPartition:
        break;
    }
  }
  // A drain whose notices are all delivered retires its partition in full:
  // any tab still on it (one a kept page opened during the delay) closes
  // now, so the slot never stays draining. Keyed to the drain, not the
  // partition name: a later run at the same slot (wiped, reserved again,
  // even draining again) shares the name and is never swept by it.
  for (const NoticeTarget& drain : retiring) {
    const bool pending =
        std::ranges::any_of(notice_targets_, [&drain](const auto& item) {
          return item.second.slot == drain.slot &&
                 item.second.generation == drain.generation;
        });
    if (!pending && tabless_ &&
        tabless_->IsCurrentDrain(drain.slot, drain.generation)) {
      ForceCloseTabsInPartition(drain.partition);
    }
  }
  if (std::optional<base::TimeTicks> next = close_notices_.NextDeadline()) {
    close_notice_timer_.Start(
        FROM_HERE, std::max(*next - now, base::TimeDelta()),
        base::BindOnce(&BrowserAutomationHost::CloseNoticedTabs,
                       base::Unretained(this)));
  }
}

BrowserAutomationHost::NoticeTarget::NoticeTarget(
    base::WeakPtr<content::WebContents> contents,
    content::StoragePartitionConfig partition,
    int slot,
    uint64_t generation)
    : contents(std::move(contents)),
      partition(std::move(partition)),
      slot(slot),
      generation(generation) {}
BrowserAutomationHost::NoticeTarget::NoticeTarget(const NoticeTarget&) =
    default;
BrowserAutomationHost::NoticeTarget&
BrowserAutomationHost::NoticeTarget::operator=(const NoticeTarget&) = default;
BrowserAutomationHost::NoticeTarget::~NoticeTarget() = default;

void BrowserAutomationHost::ForceCloseTab(tabs::TabInterface* tab) {
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
  TabStripModel* strip = window ? window->GetTabStripModel() : nullptr;
  const int index = strip ? strip->GetIndexOfTab(tab) : TabStripModel::kNoTab;
  if (index == TabStripModel::kNoTab) {
    return;
  }
  // Detached and deleted at once: no beforeunload or unload handler runs and
  // no historical tab is recorded. The window closes with its last tab.
  strip->DetachAndDeleteWebContentsAt(index);
}

void BrowserAutomationHost::ForceCloseTabsInPartition(
    const content::StoragePartitionConfig& partition) {
  Profile* profile = AutomationProfile();
  if (!profile) {
    return;
  }
  std::vector<tabs::TabHandle> to_close;
  for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) {
    if (window->GetProfile() != profile) {
      continue;
    }
    for (tabs::TabInterface* tab : window->GetAllTabInterfaces()) {
      content::StoragePartition* tab_partition =
          tab ? PartitionOf(tab->GetContents()) : nullptr;
      if (tab_partition && tab_partition->GetConfig() == partition) {
        to_close.push_back(tab->GetHandle());
      }
    }
  }
  for (const tabs::TabHandle& handle : to_close) {
    if (tabs::TabInterface* tab = handle.Get()) {
      ForceCloseTab(tab);
    }
  }
}

void BrowserAutomationHost::StopLiveObservation(TabKey tab) {
  if (auto it = watchers_.find(tab); it != watchers_.end()) {
    it->second->StopLive();
  }
}

void BrowserAutomationHost::OnTabControlChanged(TabKey tab) {
  StopLiveObservation(tab);
}

void BrowserAutomationHost::OnTabLaneChanged(
    TabKey tab, const std::optional<std::string>& lane) {
  StopLiveObservation(tab);
}

void BrowserAutomationHost::OnLaneRunEnded(const std::string& lane) {
  for (TabKey tab : registry_.OwnedTabs(lane)) {
    StopLiveObservation(tab);
  }
  // X1 I-2: the slot reservation ends with the run, before a fresh grant
  // of the lane id can see it. The store closes the run's targets on a
  // task: observers must not close tabs synchronously (lane_observers.h).
  if (tabless_) {
    tabless_->OnRunEnded(lane);
  }
}

void BrowserAutomationHost::OnLaneConnectionsChanged(const std::string& lane,
                                                     int live) {
  if (tabless_) {
    tabless_->OnLaneConnectionsChanged(lane, live);
  }
}

}  // namespace magican::automation
