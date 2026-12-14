// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/common/magican/automation_overlay.mojom.h"
#include "components/prefs/pref_change_registrar.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "ui/gfx/geometry/point_f.h"

class PrefRegistrySimple;

namespace magican {

// Display-only data published by the browser after the command/document/
// Wheel check. A null mark removes existing marks for that tab.
struct AutomationPageMark {
  mojom::OverlayAction action;
  mojom::OverlayEffectPhase phase;
  const mojom::OverlayRect* rect;
};
using AutomationPageMarkObserver =
    base::RepeatingCallback<void(content::WebContents*,
                                 const AutomationPageMark*)>;
base::CallbackListSubscription ObserveAutomationPageMarks(
    AutomationPageMarkObserver observer);

// Read-only browser-chrome projection. The view validates the document and
// Wheel revision again when painting. No pointer event is forwarded to content.
struct PeerPagePointer {
  content::WeakDocumentPtr document;
  int64_t navigation_id;
  uint64_t wheel_revision;
  std::string peer_name;
  gfx::PointF viewport_fraction;
};
using PeerPagePointerObserver =
    base::RepeatingCallback<void(content::WebContents*, const PeerPagePointer&)>;
base::CallbackListSubscription ObservePeerPagePointers(
    PeerPagePointerObserver observer);
void PublishPeerPagePointer(content::WebContents* contents,
                            const PeerPagePointer& pointer);

// The native-automation host creates this only for tabs it owns while the
// native switch is on. The host calls Clear when its ownership ends.
class AutomationOverlayController final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<AutomationOverlayController> {
 public:
  struct CommandContext {
    content::WeakDocumentPtr document;
    uint64_t revision;
    uint64_t command;
    automation::TabKey tab;
    wheel::WheelSnapshot wheel_snapshot;
  };

  static void RegisterProfilePrefs(PrefRegistrySimple* registry);
  ~AutomationOverlayController() override;

  void Update(mojom::OverlayState state, std::string cursor_name = {});
  void Clear();

  // Captured just before an accepted input command is dispatched. Pass the
  // same context to its completion so a stale result cannot repaint a tab.
  std::optional<CommandContext> BeginCommand(automation::TabKey tab,
                                             wheel::WheelSnapshot snapshot);
  void ShowEffect(const CommandContext& context,
                  mojom::OverlayAction action,
                  mojom::OverlayEffectPhase phase,
                  mojom::OverlayRectPtr rect);

 private:
  friend class AutomationOverlayBrowserTest;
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
  void DisconnectAgent();
  void PublishState();
  void FlushMove();
  bool EffectsEnabled() const;
  bool IsCurrentCommand(const CommandContext& context) const;

  std::optional<mojom::OverlayState> state_;
  std::string cursor_name_;
  std::optional<PendingMove> pending_move_;
  uint64_t revision_ = 0;
  uint64_t command_ = 0;
  content::WeakDocumentPtr bound_document_;
  mojo::AssociatedRemote<mojom::AutomationOverlayAgent> agent_;
  PrefChangeRegistrar pref_registrar_;
  base::OneShotTimer terminal_timer_;
  base::OneShotTimer move_timer_;
  base::WeakPtrFactory<AutomationOverlayController> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_OVERLAY_AUTOMATION_OVERLAY_CONTROLLER_H_
