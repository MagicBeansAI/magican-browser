// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/unguessable_token.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/ui/actions/chrome_action_id.h"
#include "chrome/browser/ui/browser_actions.h"
#include "chrome/browser/ui/browser_command_controller.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/content_settings/content_setting_image_model.h"
#include "chrome/browser/ui/omnibox/clipboard_utils.h"
#include "chrome/browser/ui/page_action/page_action_controller.h"
#include "chrome/browser/ui/page_action/page_action_properties_provider.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/extensions/extensions_container_views.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/toolbar_button_provider.h"
#include "chrome/browser/ui/views/location_bar/webui_location_bar.h"
#include "chrome/browser/ui/views/omnibox/omnibox_context_menu_mixin.h"
#include "chrome/browser/ui/views/permissions/chip/permission_chip_view.h"
#include "chrome/browser/ui/views/profiles/profile_menu_coordinator.h"
#include "chrome/browser/ui/views/toolbar/webui_app_menu_control.h"
#include "chrome/browser/ui/views/toolbar/webui_toolbar_web_view.h"
#include "chrome/browser/ui/webui/webui_toolbar/icon_table.h"
#include "chrome/browser/ui/webui/webui_toolbar/utils/toolbar_button_utils.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/grit/branded_strings.h"
#include "chrome/grit/generated_resources.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "ui/actions/actions.h"
#include "ui/base/clipboard/clipboard.h"
#include "ui/base/dragdrop/mojom/drag_drop_types.mojom.h"
#include "ui/base/interaction/element_tracker.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/touch_selection/touch_editing_controller.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/interaction/view_subregion_anchor.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_tracker.h"

namespace magican::composer {
namespace {

using Kind = mojom::ComposerGoControlKind;
using toolbar_ui_api::mojom::LhsChipIdentifier;
using toolbar_ui_api::mojom::PageActionId;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kComposerActionAnchor);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kComposerShareAnchor);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kComposerCopyAddressAnchor);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kComposerThisPageAnchor);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kComposerGoHostElement);

class ChromeAdapter;
using Owners = std::multimap<BrowserWindowInterface*, ChromeAdapter*>;
Owners& Presentations() {
  static base::NoDestructor<Owners> owners;
  return *owners;
}

struct Control {
  mojom::ComposerGoControlPtr display;
  ui::ElementIdentifier anchor_id;
  std::optional<PageActionId> action;
  std::optional<toolbar_ui_api::mojom::ContentSettingImageType> setting;
  std::optional<LhsChipIdentifier> chip;
  uint32_t permission_token = 0;
};

class EditMenu : public OmniboxContextMenuMixin<ui::SimpleMenuModel::Delegate> {
 public:
  EditMenu(views::WebView& host, base::RepeatingClosure closed)
      : OmniboxContextMenuMixin(nullptr, nullptr),
        host_(host),
        closed_(std::move(closed)) {}

  void Show(const content::ContextMenuParams& params,
            base::RepeatingCallback<bool()> is_current,
            base::RepeatingCallback<void(std::u16string)> paste_and_go) {
    if (IsShowing()) {
      return;
    }
    weak_factory_.InvalidateWeakPtrs();
    params_ = params;
    is_current_ = std::move(is_current);
    paste_and_go_ = std::move(paste_and_go);
    PrepareToShowContextMenu(
        base::BindOnce(&EditMenu::Run, weak_factory_.GetWeakPtr()));
  }

  bool IsShowing() const {
    return paste_pending_ || (runner_ && runner_->IsRunning());
  }

 private:
  using Commands = ui::TouchEditable::MenuCommands;

  bool IsContextMenuForReadOnlyOmnibox() const override { return false; }
  const gfx::FontList& FontListForContextMenu() const override {
    return views::Textfield::GetDefaultFontList();
  }
  views::Widget* GetWidgetForTextServices() override {
    return host_->GetWidget();
  }
  bool IsContextMenuTextEditingCommandEnabled(int command) const override {
    return HandleIsContextMenuTextEditingCommandEnabled(command, params_);
  }
  bool IsItemForCommandIdDynamic(int command) const override { return false; }
  bool IsCommandIdEnabled(int command) const override {
    constexpr int paste = static_cast<int>(Commands::kPaste);
    if (command == paste || command == IDC_PASTE_AND_GO) {
      return IsContextMenuTextEditingCommandEnabled(paste) &&
             HandleIsCommandIdEnabled(paste) &&
             (command != IDC_PASTE_AND_GO ||
              !ui::Clipboard::GetForCurrentThread()
                   ->IsMarkedByOriginatorAsConfidential());
    }
    return HandleIsCommandIdEnabled(command);
  }
  bool GetAcceleratorForCommandId(int command,
                                  ui::Accelerator* accelerator) const override {
    return HandleGetAcceleratorForCommandId(command, accelerator);
  }
  void ExecuteCommand(int command, int flags) override {
    if (!is_current_.Run() || !IsCommandIdEnabled(command)) {
      return;
    }
    if (command == IDC_PASTE_AND_GO) {
      paste_pending_ = true;
      GetClipboardText(
          /*notify_if_restricted=*/true,
          base::BindOnce(&EditMenu::OnPaste, weak_factory_.GetWeakPtr()));
    } else if (!HandleExecuteCommand(command, flags)) {
      if (auto* contents = host_->web_contents()) {
        HandleExecuteTextEditingCommandOnWebContents(contents, command, flags);
      }
    }
  }
  void MenuClosed(ui::SimpleMenuModel* source) override {
    if (closed_) {
      closed_.Run();
    }
  }
  void OnPaste(std::u16string text) {
    paste_pending_ = false;
    if (closed_) {
      closed_.Run();
    }
    if (is_current_.Run() && !text.empty() &&
        !ui::Clipboard::GetForCurrentThread()
             ->IsMarkedByOriginatorAsConfidential()) {
      paste_and_go_.Run(std::move(text));
    }
  }
  void Run() {
    auto* contents = host_->web_contents();
    auto* widget = host_->GetWidget();
    if (!contents || !widget || !host_->IsDrawn() || !is_current_.Run()) {
      return;
    }
    runner_.reset();
    model_ = std::make_unique<ui::SimpleMenuModel>(this);
    AddTextfieldItems(contents->GetWeakPtr(), params_, model_.get());
    const auto paste =
        model_->GetIndexOfCommandId(static_cast<int>(Commands::kPaste));
    model_->InsertItemWithStringIdAt(paste.value() + 1, IDC_PASTE_AND_GO,
                                     IDS_PASTE_AND_GO_EMPTY);
    runner_ = std::make_unique<views::MenuRunner>(
        model_.get(), views::MenuRunner::CONTEXT_MENU);
    gfx::Point point(params_.x, params_.y);
    views::View::ConvertPointToScreen(&*host_, &point);
    runner_->RunMenuAt(widget, nullptr, gfx::Rect(point, gfx::Size()),
                       views::MenuAnchorPosition::kTopLeft,
                       params_.source_type);
  }

  const raw_ref<views::WebView> host_;
  base::RepeatingClosure closed_;
  content::ContextMenuParams params_;
  base::RepeatingCallback<bool()> is_current_;
  base::RepeatingCallback<void(std::u16string)> paste_and_go_;
  std::unique_ptr<ui::SimpleMenuModel> model_;
  std::unique_ptr<views::MenuRunner> runner_;
  bool paste_pending_ = false;
  base::WeakPtrFactory<EditMenu> weak_factory_{this};
};

class ChromeAdapter final : public GoChrome,
                            public WebUIToolbarControlDelegate,
                            public webui_toolbar::IconTable::Delegate {
 public:
  ChromeAdapter(views::WebView& host,
                bool panel,
                base::RepeatingClosure menu_closed)
      : host_(host),
        panel_(panel),
        icons_(this),
        edit_menu_(host, menu_closed),
        menu_closed_(std::move(menu_closed)) {
    // ViewSubregionAnchor tracks its host through the element tracker, so
    // the Composer view needs an identifier before any bubble anchors on it.
    if (!host.GetProperty(views::kElementIdentifierKey)) {
      host.SetProperty(views::kElementIdentifierKey, kComposerGoHostElement);
    }
  }
  ~ChromeAdapter() override { Reset(); }

  void SetTarget(BrowserWindowInterface* browser,
                 content::WebContents* tab,
                 bool new_document,
                 Publish publish) override;
  void SetAnchors(
      const std::string& presentation,
      const std::vector<mojom::ComposerGoAnchorPtr>& anchors) override;
  void ShowEditMenu(
      const content::ContextMenuParams& params,
      base::RepeatingCallback<bool()> is_current,
      base::RepeatingCallback<void(std::u16string)> paste_and_go) override {
    edit_menu_.Show(params, std::move(is_current), std::move(paste_and_go));
  }
  bool IsMenuShowing() const override {
    return edit_menu_.IsShowing() ||
           (toolbar_menu_ && toolbar_menu_->IsMenuShowing());
  }
  void DragSite(const std::string& presentation) override;
  void Activate(const std::string& presentation,
                uint32_t id,
                mojom::ComposerGoTrigger trigger) override;

  ui::TrackedElement* Anchor(std::optional<actions::ActionId> action);
  bool IsActiveHost() const {
    return ExposesAnchors() && host_->GetWidget()->IsActive();
  }
  LocationBar* location() {
    return ExposesAnchors() ? location_.get() : nullptr;
  }

 private:
  void Reset();
  void SetDockProjection(bool enabled);
  void RemoveOwner();
  void RememberOwner();
  void PublishSoon();
  void PublishState();
  void AddControl(Kind kind,
                  std::string png,
                  const std::u16string& label,
                  const std::u16string& description,
                  bool enabled,
                  bool active,
                  ui::ElementIdentifier anchor_id);
  bool ExposesAnchors() const;
  bool IsCommittedTarget() const;
  views::BubbleAnchor ControlAnchor(const std::string& presentation,
                                    uint32_t id);
  ExtensionsContainerViews* ExtensionsContainer() const;

  // WebUIToolbarControlDelegate. Composer hosts only the location-bar models.
  BrowserWindowInterface* GetBrowser() override { return browser_.get(); }
  chrome::BrowserCommandController* GetCommandController() override {
    return chrome::BrowserCommandController::From(GetBrowser());
  }
  views::View* GetView() override { return &*host_; }
  views::View* GetInternalWebView() override { return GetView(); }
  content::WebContents* GetWebContents() override {
    return host_->web_contents();
  }
  WebUIToolbarUI* GetWebUIToolbarUI() const override { return nullptr; }
  void AnnounceAlert(const std::u16string& alert) override {
    host_->GetViewAccessibility().AnnounceAlert(alert);
  }
  webui_toolbar::IconTable& GetIconTable() override { return icons_; }
  const ui::ColorProvider* GetColorProvider() const override {
    return host_->GetColorProvider();
  }
  float GetScaleFactor() const override { return 1.0f; }
  void OnPreferredSizeChanged() override {}
  void OnReloadControlStateChanged(
      toolbar_ui_api::mojom::ReloadControlStatePtr) override {}
  void OnSplitTabsControlStateChanged(
      toolbar_ui_api::mojom::SplitTabsControlStatePtr) override {}
  void OnBackForwardStateChanged() override {}
  void OnHomeControlStateChanged(
      toolbar_ui_api::mojom::HomeControlStatePtr) override {}
  void OnPerformanceInterventionControlStateChanged(
      toolbar_ui_api::mojom::PerformanceInterventionControlStatePtr) override {}
  void OnAppMenuControlStateChanged(
      toolbar_ui_api::mojom::AppMenuControlStatePtr) override {
    if (menu_closed_ && !IsMenuShowing()) {
      menu_closed_.Run();
    }
  }
  void OnOverflowButtonControlStateChanged(
      toolbar_ui_api::mojom::OverflowButtonControlStatePtr) override {}
  void OnBatterySaverControlStateChanged(
      toolbar_ui_api::mojom::BatterySaverControlStatePtr) override {}
  void OnOmniboxViewStateChanged(
      toolbar_ui_api::mojom::OmniboxViewStatePtr) override {}
  void OnLocationBarFlagsChanged(
      toolbar_ui_api::mojom::LocationBarFlagsPtr) override {}
  void OnSelectedKeywordChanged(
      toolbar_ui_api::mojom::SelectedKeywordStatePtr) override {}
  void OnLhsChipsStateChanged(
      toolbar_ui_api::mojom::LhsChipsStatePtr state) override {
    leading_ = std::move(state);
    PublishSoon();
  }
  void OnPinnedToolbarActionsStateChanged(
      std::vector<toolbar_ui_api::mojom::PinnedToolbarActionStatePtr>)
      override {}
  void OnExtensionsStateChanged(
      std::vector<extensions_bar::mojom::ExtensionActionInfoPtr>) override {}
  void OnContentSettingChanged(
      std::vector<toolbar_ui_api::mojom::ContentSettingImageStatePtr> state)
      override {
    settings_ = std::move(state);
    PublishSoon();
  }
  void OnPageActionChanged(
      std::vector<toolbar_ui_api::mojom::PageActionStatePtr>) override {
    PublishSoon();
  }
  void OnAvatarControlStateChanged(
      toolbar_ui_api::mojom::AvatarControlStatePtr) override {}
  void OnMediaControlStateChanged(
      toolbar_ui_api::mojom::MediaControlStatePtr) override {}
  void OnGlicButtonStateChanged(
      toolbar_ui_api::mojom::GlicButtonStatePtr) override {}
  void OnFocusRequested(
      toolbar_ui_api::mojom::FocusRequestTarget target) override {
    // AU1.language.DL6 slice 2: a user press in the Go location entry
    // delegates to the owning window's admitted composer bar, mirroring the
    // web startInBar() handoff. A bar that declines (not admitted or hidden)
    // keeps the entry's existing behavior below; non-user requests (e.g. tab
    // focus restoration) never delegate.
    if (target == toolbar_ui_api::mojom::FocusRequestTarget::
                      kLocationBarUserInitiated &&
        browser_ && FocusGoLocationEntryInComposerBar(*browser_)) {
      return;
    }
  }
  void OverflowButtonClicked(ui::ElementIdentifier) override {}
  std::optional<GURL> ConsumeDroppedUrl(const gfx::PointF&) override {
    return std::nullopt;
  }
  ui::TrackedElement* GetLocationBarElement(ui::ElementIdentifier id) override {
    for (const auto& [item, anchor] : anchors_) {
      if (anchor && anchor->identifier() == id) {
        return anchor.get();
      }
    }
    return nullptr;
  }
  const toolbar_ui_api::mojom::ToolbarState& GetState() const override {
    return toolbar_state_;
  }

  const raw_ref<views::WebView> host_;
  const bool panel_;
  webui_toolbar::IconTable icons_;
  toolbar_ui_api::mojom::ToolbarState toolbar_state_;
  base::WeakPtr<BrowserWindowInterface> browser_;
  // Kept separately as a map key so teardown never dereferences a dead window.
  raw_ptr<BrowserWindowInterface, DisableDanglingPtrDetection> owner_key_ =
      nullptr;
  base::WeakPtr<content::WebContents> tab_;
  int entry_id_ = 0;
  Publish publish_;
  std::unique_ptr<WebUILocationBar> location_;
  views::ViewTracker native_bar_;
  toolbar_ui_api::mojom::LhsChipsStatePtr leading_;
  std::vector<toolbar_ui_api::mojom::ContentSettingImageStatePtr> settings_;
  std::vector<Control> controls_;
  std::map<uint32_t, std::unique_ptr<views::ViewSubregionAnchor>> anchors_;
  mojom::ComposerGoChromePtr sent_;
  EditMenu edit_menu_;
  base::RepeatingClosure menu_closed_;
  std::unique_ptr<WebUIAppMenuControl> toolbar_menu_;
  bool publish_pending_ = false;
  base::WeakPtrFactory<ChromeAdapter> weak_factory_{this};
};

void ChromeAdapter::SetDockProjection(bool enabled) {
  auto* native_bar = static_cast<LocationBarView*>(native_bar_.view());
  if (native_bar && native_bar->GetWidget() == host_->GetWidget()) {
    native_bar->SetComposerPageControls(enabled);
  }
}

void ChromeAdapter::RemoveOwner() {
  if (!owner_key_) {
    return;
  }
  const auto [first, last] = Presentations().equal_range(owner_key_);
  const auto it = std::find_if(
      first, last, [&](const auto& entry) { return entry.second == this; });
  if (it != last) {
    Presentations().erase(it);
  }
  owner_key_ = nullptr;
}

void ChromeAdapter::RememberOwner() {
  RemoveOwner();
  owner_key_ = browser_.get();
  if (owner_key_) {
    Presentations().emplace(owner_key_, this);
  }
}

void ChromeAdapter::Reset() {
  toolbar_menu_.reset();
  SetDockProjection(false);
  native_bar_.SetView(nullptr);
  RemoveOwner();
  anchors_.clear();
  location_.reset();
  settings_.clear();
  leading_.reset();
  controls_.clear();
  sent_.reset();
  entry_id_ = 0;
  tab_.reset();
  browser_.reset();
}

bool ChromeAdapter::IsCommittedTarget() const {
  if (!browser_ || !tab_ ||
      browser_->GetTabStripModel()->GetActiveWebContents() != tab_.get()) {
    return false;
  }
  auto& controller = tab_->GetController();
  const auto* entry = controller.GetLastCommittedEntry();
  return entry && !entry->IsInitialEntry() &&
         entry->GetUniqueID() == entry_id_ &&
         controller.GetVisibleEntry() == entry;
}

bool ChromeAdapter::ExposesAnchors() const {
  return location_ && host_->IsDrawn() && !anchors_.empty() &&
         IsCommittedTarget();
}

void ChromeAdapter::SetTarget(BrowserWindowInterface* browser,
                              content::WebContents* tab,
                              bool new_document,
                              Publish publish) {
  publish_ = std::move(publish);
  auto* entry = tab ? tab->GetController().GetLastCommittedEntry() : nullptr;
  const int entry_id = entry ? entry->GetUniqueID() : 0;
  if (new_document || browser != browser_.get() || tab != tab_.get() ||
      entry_id != entry_id_) {
    Reset();
    browser_ = browser ? browser->GetWeakPtr() : nullptr;
    tab_ = tab ? tab->GetWeakPtr() : nullptr;
    entry_id_ = entry_id;
    if (publish_) {
      publish_.Run(nullptr);
    }
  }
  if (!IsCommittedTarget() || !host_->GetWidget() ||
      !host_->GetColorProvider()) {
    return;
  }
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  auto* native_bar =
      browser_view ? browser_view->GetLocationBarView() : nullptr;
  if (!native_bar || native_bar->GetWebContents() != tab) {
    return;
  }
  if (!location_) {
    native_bar_.SetView(native_bar);
    location_ =
        std::make_unique<WebUILocationBar>(browser, native_bar->delegate(),
                                           /*composer=*/true);
    location_->Init(this);
  }
  location_->UpdateWithoutTabRestore();
  PublishSoon();
}

void ChromeAdapter::PublishSoon() {
  if (publish_pending_) {
    return;
  }
  publish_pending_ = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&ChromeAdapter::PublishState, weak_factory_.GetWeakPtr()));
}

void ChromeAdapter::AddControl(Kind kind,
                               std::string png,
                               const std::u16string& label,
                               const std::u16string& description,
                               bool enabled,
                               bool active,
                               ui::ElementIdentifier anchor_id) {
  Control control;
  control.display = mojom::ComposerGoControl::New(
      static_cast<uint32_t>(controls_.size() + 1), kind, std::move(png),
      base::UTF16ToUTF8(label), base::UTF16ToUTF8(description), enabled,
      active);
  control.anchor_id = anchor_id;
  controls_.push_back(std::move(control));
}

void ChromeAdapter::PublishState() {
  publish_pending_ = false;
  if (!publish_ || !location_ || !leading_ || !IsCommittedTarget()) {
    if (sent_ && publish_) {
      sent_.reset();
      anchors_.clear();
      SetDockProjection(false);
      publish_.Run(nullptr);
    }
    return;
  }
  auto previous = std::exchange(controls_, {});
  auto& site = *leading_->security_chip;
  AddControl(
      Kind::kSite, icons_.RasterizedDataUrl(site.icon), site.text,
      site.accessibility_state->label.empty() ? site.tooltip
                                              : site.accessibility_state->label,
      site.is_clickable, site.is_context_menu_visible, kLocationIconElementId);
  controls_.back().chip = LhsChipIdentifier::kLocationIcon;
  auto add_permission = [&](const auto& chip, LhsChipIdentifier identifier,
                            ui::ElementIdentifier element) {
    if (chip.is_visible) {
      AddControl(Kind::kPermission,
                 location_->ComposerPermissionIcon(identifier),
                 chip.is_fully_collapsed ? std::u16string() : chip.message,
                 chip.accessibility_name.empty() ? chip.tooltip
                                                 : chip.accessibility_name,
                 true, chip.should_show_blocked_icon, element);
      controls_.back().chip = identifier;
      controls_.back().permission_token = chip.state_token;
    }
  };
  add_permission(*leading_->permission_dashboard->indicator_chip,
                 LhsChipIdentifier::kPermissionIndicator,
                 PermissionChipView::kIndicatorChipElementId);
  add_permission(*leading_->permission_dashboard->request_chip,
                 LhsChipIdentifier::kPermissionRequest,
                 PermissionChipView::kPermissionRequestChipElementId);
  for (const auto& state : settings_) {
    const auto* model =
        location_->content_setting_image_control().GetModel(state->type);
    if (!model) {
      continue;
    }
    AddControl(Kind::kContentSetting,
               location_->ComposerContentSettingIcon(state->type),
               state->explanatory_string,
               state->accessibility_string.empty()
                   ? state->tooltip
                   : state->accessibility_string,
               true, state->is_blocked, model->GetElementIdentifier());
    controls_.back().setting = state->type;
  }
  auto page_actions = location_->page_action_control().GetPageActionStates();
  std::stable_partition(
      page_actions.begin(), page_actions.end(), [](const auto& state) {
        return state->page_action_id == PageActionId::kActionBookmarkThisTab;
      });
  const page_actions::PageActionPropertiesProvider provider;
  for (const auto& state : page_actions) {
    if (state->page_action_id == PageActionId::kActionAiMode) {
      continue;
    }
    const actions::ActionId action =
        webui_toolbar::MojomPageActionIdToActionId(state->page_action_id);
    auto* browser_actions = BrowserActions::From(browser_.get());
    if (!browser_actions) {
      continue;
    }
    auto* root = browser_actions->root_action_item();
    auto* item = actions::ActionManager::Get().FindAction(action, root);
    if (!item) {
      continue;
    }
    const auto element = provider.Contains(action)
                             ? provider.GetProperties(action).element_identifier
                             : ui::ElementIdentifier();
    const Kind kind =
        !panel_ && state->page_action_id == PageActionId::kActionBookmarkThisTab
            ? Kind::kBookmark
            : Kind::kPageAction;
    AddControl(kind, icons_.RasterizedDataUrl(state->icon),
               state->should_show_chip ? state->text : std::u16string(),
               state->accessible_name.empty() ? state->tooltip_text
                                              : state->accessible_name,
               item->GetEnabled(), state->is_active,
               element ? element : kComposerActionAnchor);
    controls_.back().action = state->page_action_id;
  }
  if (tab_->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
      GetCommandController()->IsCommandEnabled(IDC_SHARING_HUB)) {
    const auto label = l10n_util::GetStringUTF16(IDS_SHARING_HUB_TOOLTIP);
    AddControl(Kind::kShare, std::string(), label, label, true, false,
               kComposerShareAnchor);
  }
  if (!panel_ && tab_->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
      chrome::CanCopyUrl(browser_.get())) {
    const auto label = l10n_util::GetStringUTF16(IDS_COPY_URL);
    AddControl(Kind::kCopyAddress, std::string(), label, label, true, false,
               kComposerCopyAddressAnchor);
  }
  if (!panel_) {
    const auto* browser_view =
        BrowserView::GetBrowserViewForBrowser(browser_.get());
    if (browser_view && browser_view->HasNotifiersOverlay()) {
      AddControl(Kind::kThisPage, std::string(), u"¶", u"This page", true,
                 false, kComposerThisPageAnchor);
    }
  }
  if (panel_ && GetCommandController()->IsCommandEnabled(IDC_SHOW_APP_MENU)) {
    const auto label = l10n_util::GetStringUTF16(IDS_APPMENU_TOOLTIP);
    AddControl(Kind::kToolbar, std::string(), label, label, true, false,
               kToolbarAppMenuButtonElementId);
  }
  if (panel_ && ProfileMenuCoordinator::From(browser_.get()) &&
      GetCommandController()->IsCommandEnabled(IDC_SHOW_AVATAR_MENU)) {
    const auto label =
        l10n_util::GetStringUTF16(IDS_PROFILES_PROFILE_BUBBLE_ACCESSIBLE_TITLE);
    AddControl(Kind::kProfile, std::string(), label, label, true, false,
               kToolbarAvatarButtonElementId);
  }
  if (auto* extensions = panel_ ? ExtensionsContainer() : nullptr;
      extensions && extensions->CanToggleExtensionsMenuAt()) {
    const auto label = l10n_util::GetStringUTF16(IDS_EXTENSIONS_MENU_TITLE);
    AddControl(Kind::kExtensions, std::string(), label, label, true, false,
               kExtensionsMenuButtonElementId);
  }
  auto snapshot = mojom::ComposerGoChrome::New();
  for (const auto& control : controls_) {
    snapshot->controls.push_back(control.display.Clone());
  }
  // Controls can keep their DOM anchors across changes that only affect
  // presentation. A different native target or permission epoch retires them.
  if (sent_ && previous.size() == controls_.size() &&
      std::ranges::equal(previous, controls_, {}, &Control::permission_token,
                         &Control::permission_token) &&
      std::ranges::equal(previous, controls_, {}, &Control::anchor_id,
                         &Control::anchor_id) &&
      std::ranges::equal(previous, controls_, {}, &Control::action,
                         &Control::action) &&
      std::ranges::equal(previous, controls_, {}, &Control::chip,
                         &Control::chip) &&
      std::ranges::equal(previous, controls_, {}, &Control::setting,
                         &Control::setting)) {
    snapshot->presentation_id = sent_->presentation_id;
  } else {
    snapshot->presentation_id = base::UnguessableToken::Create().ToString();
    anchors_.clear();
  }
  if (snapshot == sent_) {
    return;
  }
  sent_ = snapshot.Clone();
  publish_.Run(std::move(snapshot));
}

void ChromeAdapter::SetAnchors(
    const std::string& presentation,
    const std::vector<mojom::ComposerGoAnchorPtr>& anchors) {
  if (!sent_ || presentation != sent_->presentation_id ||
      !IsCommittedTarget() || !host_->GetWidget()) {
    return;
  }
  std::map<uint32_t, std::unique_ptr<views::ViewSubregionAnchor>> next;
  const gfx::Rect bounds = host_->GetLocalBounds();
  for (const auto& rect : anchors) {
    if (rect->id == 0 || rect->id > controls_.size() ||
        next.contains(rect->id) ||
        rect->x > static_cast<uint32_t>(bounds.width()) ||
        rect->y > static_cast<uint32_t>(bounds.height()) || rect->width == 0 ||
        rect->width > static_cast<uint32_t>(bounds.width()) - rect->x ||
        rect->height == 0 ||
        rect->height > static_cast<uint32_t>(bounds.height()) - rect->y) {
      continue;
    }
    const auto id = controls_[rect->id - 1].anchor_id;
    if (!id) {
      continue;
    }
    auto& anchor = anchors_[rect->id];
    if (!anchor) {
      anchor = std::make_unique<views::ViewSubregionAnchor>(id, *host_);
    }
    anchor->MaybeUpdateAnchor(
        gfx::Rect(rect->x, rect->y, rect->width, rect->height));
    next.emplace(rect->id, std::move(anchor));
  }
  anchors_.swap(next);
  // The document still owns the dock projection while Go controls are
  // tucked. Individual bubbles can use only currently visible anchors.
  SetDockProjection(host_->IsDrawn() && IsCommittedTarget());
  if (ExposesAnchors()) {
    if (!owner_key_ || IsActiveHost()) {
      RememberOwner();
    }
  } else {
    RemoveOwner();
  }
}

ui::TrackedElement* ChromeAdapter::Anchor(
    std::optional<actions::ActionId> action) {
  if (!ExposesAnchors()) {
    return nullptr;
  }
  for (const auto& control : controls_) {
    if ((action == kActionSharingHub &&
         control.display->kind == Kind::kShare) ||
        (action && control.action &&
         webui_toolbar::MojomPageActionIdToActionId(*control.action) ==
             *action) ||
        (!action && control.chip == LhsChipIdentifier::kLocationIcon)) {
      auto it = anchors_.find(control.display->id);
      if (it != anchors_.end()) {
        return it->second.get();
      }
    }
  }
  return nullptr;
}

views::BubbleAnchor ChromeAdapter::ControlAnchor(
    const std::string& presentation,
    uint32_t id) {
  if (sent_ && sent_->presentation_id == presentation && IsActiveHost()) {
    if (auto it = anchors_.find(id); it != anchors_.end()) {
      return views::BubbleAnchor(it->second.get());
    }
  }
  return {};
}

ExtensionsContainerViews* ChromeAdapter::ExtensionsContainer() const {
  auto* provider = ToolbarButtonProvider::From(browser_.get());
  return provider ? provider->GetExtensionsContainerViews() : nullptr;
}

void ChromeAdapter::DragSite(const std::string& presentation) {
  if (sent_ && presentation == sent_->presentation_id && ExposesAnchors() &&
      Anchor(std::nullopt) &&
      tab_->GetLastCommittedURL().SchemeIsHTTPOrHTTPS()) {
    location_->OnLhsChipDrag(LhsChipIdentifier::kLocationIcon,
                             ui::mojom::DragEventSource::kMouse);
  }
}

void ChromeAdapter::Activate(const std::string& presentation,
                             uint32_t id,
                             mojom::ComposerGoTrigger trigger) {
  if (!ExposesAnchors() || !sent_ || presentation != sent_->presentation_id ||
      !anchors_.contains(id) || id == 0 || id > controls_.size()) {
    return;
  }
  const auto& control = controls_[id - 1];
  if (!control.display->enabled) {
    return;
  }
  RememberOwner();
  const bool pointer = trigger == mojom::ComposerGoTrigger::kPointer;
  if (control.display->kind == Kind::kThisPage) {
    if (auto* browser_view =
            BrowserView::GetBrowserViewForBrowser(browser_.get())) {
      browser_view->OpenThisPageNotifiers(anchors_.at(id)->GetScreenBounds());
    }
  } else if (control.display->kind == Kind::kShare &&
             GetCommandController()->IsCommandEnabled(IDC_SHARING_HUB)) {
    chrome::SharingHub(browser_.get());
  } else if (control.display->kind == Kind::kCopyAddress &&
             tab_->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
             chrome::CanCopyUrl(browser_.get())) {
    chrome::CopyURL(browser_.get(), tab_.get());
  } else if (control.display->kind == Kind::kToolbar &&
             GetCommandController()->IsCommandEnabled(IDC_SHOW_APP_MENU)) {
    if (!toolbar_menu_) {
      toolbar_menu_ = std::make_unique<WebUIAppMenuControl>(*this);
    }
    toolbar_menu_->HandleContextMenu(
        anchors_.at(id)->GetScreenBounds(),
        pointer ? ui::mojom::MenuSourceType::kMouse
                : ui::mojom::MenuSourceType::kKeyboard);
  } else if (control.display->kind == Kind::kProfile &&
             GetCommandController()->IsCommandEnabled(IDC_SHOW_AVATAR_MENU)) {
    if (auto* profile = ProfileMenuCoordinator::From(browser_.get())) {
      profile->Show(
          /*is_source_accelerator=*/!pointer, /*from_avatar_promo=*/false, {},
          base::BindRepeating(
              [](base::WeakPtr<ChromeAdapter> adapter,
                 const std::string& presentation, uint32_t id) {
                return adapter ? adapter->ControlAnchor(presentation, id)
                               : views::BubbleAnchor();
              },
              weak_factory_.GetWeakPtr(), presentation, id));
    }
  } else if (control.display->kind == Kind::kExtensions) {
    auto* extensions = ExtensionsContainer();
    if (extensions && extensions->CanToggleExtensionsMenuAt()) {
      extensions->ToggleExtensionsMenuAt(ControlAnchor(presentation, id));
    }
  } else if (control.chip) {
    location_->OnLhsChipClicked(*control.chip, pointer,
                                control.permission_token);
  } else if (control.setting) {
    location_->content_setting_image_control().ShowContentSettingsBubble(
        *control.setting, pointer, base::DoNothing());
  } else if (control.action) {
    location_->page_action_control().OnPageActionClick(
        *control.action,
        pointer ? page_actions::PageActionTrigger::kMouse
                : page_actions::PageActionTrigger::kKeyboard,
        base::DoNothing());
  }
}

ChromeAdapter* ActivePresentation(BrowserWindowInterface& browser) {
  const auto [first, last] = Presentations().equal_range(&browser);
  ChromeAdapter* latest_visible = nullptr;
  for (auto it = first; it != last; ++it) {
    auto* adapter = it->second;
    if (adapter->IsActiveHost()) {
      return adapter;
    }
    if (adapter->location()) {
      latest_visible = adapter;
    }
  }
  return latest_visible;
}

}  // namespace

std::unique_ptr<GoChrome> CreateGoChrome(views::WebView& host,
                                         bool panel,
                                         base::RepeatingClosure menu_closed) {
  return std::make_unique<ChromeAdapter>(host, panel, std::move(menu_closed));
}

ui::TrackedElement* GetGoActionAnchor(BrowserWindowInterface& browser,
                                      std::optional<actions::ActionId> action) {
  auto* adapter = ActivePresentation(browser);
  return adapter ? adapter->Anchor(action) : nullptr;
}

LocationBar* GetGoLocationBar(BrowserWindowInterface& browser) {
  auto* adapter = ActivePresentation(browser);
  return adapter ? adapter->location() : nullptr;
}

bool FocusGoLocationEntryInComposerBar(BrowserWindowInterface& browser) {
  if (!ActivePresentation(browser)) {
    // No Go presentation owns the location entry for this window.
    return false;
  }
  auto* view = BrowserView::GetBrowserViewForBrowser(&browser);
  return view && view->FocusComposerBarEntry();
}
}  // namespace magican::composer
