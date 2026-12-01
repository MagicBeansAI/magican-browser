// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chrome/common/magican/automation_overlay.mojom.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_observer.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "third_party/blink/public/common/input/web_input_event.h"

class PrefRegistrySimple;

namespace magican {

// The native-automation host creates this only for tabs it owns while the
// native switch is on. The host calls Clear when its ownership ends.
class AutomationOverlayController final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<AutomationOverlayController>,
      public mojom::AutomationOverlayHost,
      public content::RenderWidgetHost::InputEventObserver,
      public content::RenderWidgetHostObserver {
 public:
  using ControlRequestHandler = base::RepeatingCallback<
      bool(std::string_view, std::string_view, mojom::OverlayControlAction)>;

  struct CommandContext {
    content::WeakDocumentPtr document;
    uint64_t revision;
    uint64_t command;
  };

  static void RegisterProfilePrefs(PrefRegistrySimple* registry);
  ~AutomationOverlayController() override;

  void Update(std::string_view lane,
              std::string_view execution_id,
              mojom::OverlayState state);
  // Only provide a live handler after C2's WorldGuard and X1's V8 inspector
  // fence are active. The handler must recheck lane ownership and execution
  // identity before calling BrowserAutomationHost::RequestExecutionControl.
  void SetControlRequestHandler(ControlRequestHandler handler,
                                bool control_connection_available);
  void Clear();

  // Captured just before an accepted input command is dispatched. Pass the
  // same context to its completion so a stale result cannot repaint a tab.
  std::optional<CommandContext> BeginCommand();
  void ShowEffect(const CommandContext& context,
                  mojom::OverlayAction action,
                  mojom::OverlayEffectPhase phase,
                  mojom::OverlayRectPtr rect);

  // mojom::AutomationOverlayHost:
  void RequestAction(mojom::OverlayControlAction action,
                     bool is_trusted,
                     uint64_t revision) override;

  // content::RenderWidgetHost::InputEventObserver:
  void OnInputEvent(
      const content::RenderWidgetHost& host,
      const blink::WebInputEvent& event,
      content::RenderWidgetHost::InputEventObserver::InputEventSource source)
      override;
  void RenderWidgetHostDestroyed(
      content::RenderWidgetHost* widget_host) override;

 private:
  friend class content::WebContentsUserData<AutomationOverlayController>;

  struct PendingMove {
    CommandContext context;
    mojom::OverlayAction action;
    mojom::OverlayRectPtr rect;
  };

  explicit AutomationOverlayController(content::WebContents* contents);

  void PrimaryPageChanged(content::Page& page) override;
  void DidFinishLoad(content::RenderFrameHost* frame,
                     const GURL& validated_url) override;
  void WebContentsDestroyed() override;

  bool BindAgent();
  void OnControlActionTimeout();
  void DisconnectAgent();
  void PublishState();
  void FlushMove();
  bool EffectsEnabled() const;
  bool IsCurrentCommand(const CommandContext& context) const;

  std::string execution_id_;
  std::string lane_;
  std::optional<mojom::OverlayState> state_;
  ControlRequestHandler control_request_handler_;
  std::optional<mojom::OverlayControlAction> pending_action_;
  bool control_connection_available_ = false;
  bool last_pointer_or_key_was_from_debugger_ = false;
  raw_ptr<content::RenderWidgetHost> observed_widget_ = nullptr;
  std::optional<PendingMove> pending_move_;
  uint64_t revision_ = 0;
  uint64_t command_ = 0;
  content::WeakDocumentPtr bound_document_;
  mojo::AssociatedRemote<mojom::AutomationOverlayAgent> agent_;
  mojo::AssociatedReceiver<mojom::AutomationOverlayHost> host_receiver_{this};
  PrefChangeRegistrar pref_registrar_;
  base::OneShotTimer terminal_timer_;
  base::OneShotTimer move_timer_;
  base::OneShotTimer control_action_timer_;
  base::WeakPtrFactory<AutomationOverlayController> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_
