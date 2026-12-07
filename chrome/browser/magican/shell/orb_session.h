// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_ORB_SESSION_H_
#define CHROME_BROWSER_MAGICAN_SHELL_ORB_SESSION_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "chrome/browser/magican/shell/draw_tutor_session.h"

namespace magican::shell {

// The ear is hidden until a command shows it. Expanded is not a place
// the Orb sits. Spotlight is the center conversation.
enum class OrbMode {
  kHidden,
  kResting,
  kSpotlight,
  kSettling,
};

// Snake case, matching the presentation the Orb surface already reads.
std::string_view OrbModeName(OrbMode mode);

// Transition lengths from the production Orb. Reduced motion uses 0.
// The session does not sleep for any of them.
inline constexpr uint64_t kOrbWakeHoldMs = 1250;
inline constexpr uint64_t kOrbSettleMs = 520;
inline constexpr uint64_t kOrbPresentMs = 260;
inline constexpr uint64_t kOrbEdgeSlideMs = 220;
// The startup card holds this long. The session does not time it.
inline constexpr uint64_t kOrbIntroHoldMs = 3200;

inline constexpr char kNotchOrbLabel[] = "magician-notch-orb";

// One display's top band, in points. The widths are the visible parts
// on either side of the camera housing.
struct NotchAreas {
  double top_inset_points = 0;
  double screen_width_points = 0;
  double left_visible_width_points = 0;
  double right_visible_width_points = 0;
};

// A housing that passed the production predicate. Zeros are no notch.
struct NotchMetrics {
  double top_inset_points = 0;
  double notch_width_points = 0;
  bool has_notch = false;
};

// Obscured width is the screen minus the two visible top bands. A notch
// needs a top inset past half a point, both bands present, and an
// obscured width past 24 and short of the whole screen.
NotchMetrics NotchFromVisibleTopAreas(const NotchAreas& areas);

// One screen the reader walked. `name` is the localized display name.
struct ScreenNotchSample {
  std::string name;
  NotchAreas areas;
};

// Prefers a screen whose name contains "built-in", even when that
// screen has no notch. Otherwise the first notched screen. An empty
// list is no notch.
NotchMetrics NotchFromScreens(const std::vector<ScreenNotchSample>& screens);

// Supplies the top-band areas. False means this process cannot see a
// screen yet. `areas` is left unchanged.
class NotchGeometrySource {
 public:
  virtual ~NotchGeometrySource();

  virtual bool Read(NotchAreas* areas) = 0;
};

// The installed source. It does not invent a notch.
class AbsentNotchGeometry : public NotchGeometrySource {
 public:
  AbsentNotchGeometry();
  ~AbsentNotchGeometry() override;

  bool Read(NotchAreas* areas) override;
};

// A dragged spot, as a fraction of the screen. It does not undock the ear.
struct OrbPlacement {
  double x = 0;
  double y = 0;
};

// What the browser asks the signed notch window to show. Lane H creates
// that window. This slice only records the request.
struct OrbSurfacePresentation {
  std::string label;
  OrbMode mode = OrbMode::kHidden;
  // The transition that just started. A poll leaves this at 0.
  uint64_t duration_ms = 0;
  bool notch = false;
  bool docked = true;
  double notch_width_points = 0;
  double notch_height_points = 0;
  uint64_t revision = 0;
  bool inbox_open = false;
  uint32_t attention_count = 0;
  bool voice_visible = true;
  bool voice_drawer_open = false;
  // Lane U5 owns the work dots. Both stay closed here.
  bool runs_panel_open = false;
  std::string runs_panel_run;
  bool visible = false;
  // Saved home the window frames with. Empty is the right-edge ear.
  // `reset_home` is true only on the present that forgot that home.
  std::optional<OrbPlacement> resting;
  std::optional<OrbPlacement> expanded;
  std::optional<double> dock_y;
  bool reset_home = false;
};

// Production acquisition waits on lane H. Acquire updates one window.
// It is not a refcount. Release runs once, after this session has
// asked for the window.
class NotchOrbAcquisition {
 public:
  virtual ~NotchOrbAcquisition();

  // False when no signed window was acquired.
  virtual bool Acquire(const OrbSurfacePresentation& presentation) = 0;
  virtual void Release() = 0;
};

// Records the request and declines the signed window. It does not
// create an NSPanel and it does not call the supervisor.
class StubNotchOrbAcquisition : public NotchOrbAcquisition {
 public:
  StubNotchOrbAcquisition();
  ~StubNotchOrbAcquisition() override;

  bool Acquire(const OrbSurfacePresentation& presentation) override;
  void Release() override;

  int acquire_count() const { return acquire_count_; }
  int release_count() const { return release_count_; }
  const OrbSurfacePresentation& last() const { return last_; }

 private:
  int acquire_count_ = 0;
  int release_count_ = 0;
  OrbSurfacePresentation last_;
};

struct OrbHotkeyHint {
  std::string keys;
  std::string action;
};

struct OrbIntro {
  bool visible = false;
  std::vector<OrbHotkeyHint> hints;
};

// The voice machine, not the notch geometry. An empty phase is absent.
// The shell leaves this off. Lane H3 publishes a live snapshot.
struct OrbVoiceSnapshot {
  uint64_t revision = 0;
  std::string state;
  std::string status;
  std::string phase;
  bool window_open = false;
};

// Session-local home. Nothing here is written to a config file.
struct OrbHome {
  std::optional<OrbPlacement> resting;
  std::optional<OrbPlacement> expanded;
  std::optional<double> dock_y;
};

// Question badge only. The answer queue and the work dots stay with U5.
struct OrbAttention {
  bool inbox_open = false;
  uint32_t attention_count = 0;
};

// Tutor runs the ear may draw. `answered` is false when the draw
// session has no engine answer. An empty `runs` can still be an answer.
struct OrbTutorHandoff {
  bool answered = false;
  std::vector<TutorRun> runs;
};

// Browser owner of the notch Orb presentation (lane U4). UI thread
// only. The page has no JS bridge. The helper's orb panel stays in
// the helper. This session does not call PublishDesktopDutyQueue, and
// it does not start a voice conversation.
class OrbSession {
 public:
  // Both pointers are not owned and must outlive this session.
  OrbSession(NotchOrbAcquisition* acquisition, NotchGeometrySource* geometry);
  OrbSession(const OrbSession&) = delete;
  OrbSession& operator=(const OrbSession&) = delete;
  ~OrbSession();

  // May be null. Tutor commands stay on that session.
  void SetTutorSession(DrawTutorSession* session);

  OrbIntro GetIntro() const;
  OrbVoiceSnapshot GetSnapshot() const;
  // Stores a voice snapshot. It does not show the notch window.
  void SetVoiceSnapshot(OrbVoiceSnapshot snapshot);

  // The poll. `duration_ms` is 0. Notch geometry is included.
  OrbSurfacePresentation GetPresentation();

  // Both open the center Orb, close the voice drawer, and close
  // the Attention inbox. The question count stays.
  void Expand();
  void Spotlight();
  // Forgets a dragged spot and settles to the right-edge ear.
  // That present carries `reset_home` until a window accepts it.
  void ResetHome();
  // No-op during the intro, away from resting, while a resting spot
  // is saved, or when the flag is unchanged.
  void SetEdgeOpen(bool open);
  void Collapse();
  void SetReducedMotion(bool reduced);
  // No-op in spotlight or while settling. Opening from hidden rests.
  // Opening the drawer closes the Attention inbox.
  void ToggleVoiceDrawer();

  // Once per session. An empty side, or a side over 240 bytes, is
  // dropped. At most eight hints are kept. None left marks it played
  // and does not show. The returned generation is 0 when the card
  // did not open. `kOrbIntroHoldMs` is the hold the caller times.
  uint64_t PlayIntro(std::vector<OrbHotkeyHint> hints);
  // No-op unless `generation` is the open card.
  void FinishIntro(uint64_t generation);

  // No-op unless `generation` is the in-flight settle. The caller
  // times `kOrbSettleMs`. Reduced motion never starts that settle.
  void CompleteMotion(uint64_t generation);

  // An explicit measurement. It sticks, including a notchless one.
  // It does not show a hidden window. A window already showing is
  // asked again with duration 0.
  void SetNotchAreas(NotchAreas areas);

  // A dragged home. A non-finite value refuses the whole update.
  // Finite spots are clamped to the screen. No file is written.
  // A window already showing is asked again with duration 0.
  bool RememberHome(OrbHome home);

  // Badge fields for lane U5. It does not open the answers window
  // and it does not show a hidden ear. Opening the inbox closes
  // the voice drawer. A closed inbox leaves the drawer alone.
  void SetAttention(OrbAttention attention);

  OrbTutorHandoff TutorHandoff();

  bool edge_open() const { return edge_open_; }
  bool drawer_hold_closed() const { return voice_drawer_hold_closed_; }
  bool drawer_manual() const { return voice_drawer_manual_; }
  uint64_t idle_generation() const { return idle_generation_; }
  uint64_t revision() const { return revision_; }
  bool window_wanted() const { return window_wanted_; }
  bool window_acquired() const { return window_acquired_; }
  const OrbHome& home() const { return home_; }

 private:
  // Closes the strip without the hold-closed latch.
  void CloseDrawer();
  // Drops the open flag. The question count stays.
  void CloseInbox();
  void EnterSpotlight();
  void Settle();
  void Present(uint64_t duration_ms);
  // Asks for the window. A declined ask keeps a pending reset.
  void Deliver(const OrbSurfacePresentation& presentation);
  // True when a screen read just stuck. A failed read is tried again.
  bool EnsureGeometry();
  OrbSurfacePresentation Current() const;
  void Bump();

  const raw_ptr<NotchOrbAcquisition> acquisition_;
  const raw_ptr<NotchGeometrySource> geometry_;
  raw_ptr<DrawTutorSession> tutor_;
  OrbMode mode_ = OrbMode::kHidden;
  uint64_t revision_ = 0;
  NotchMetrics metrics_;
  bool geometry_locked_ = false;
  bool reduced_motion_ = false;
  bool voice_visible_ = true;
  bool voice_drawer_open_ = false;
  bool voice_drawer_hold_closed_ = false;
  bool voice_drawer_manual_ = false;
  uint64_t idle_generation_ = 0;
  bool edge_open_ = false;
  bool intro_open_ = false;
  bool intro_played_ = false;
  uint64_t intro_generation_ = 0;
  std::vector<OrbHotkeyHint> intro_hints_;
  OrbHome home_;
  // True until a window accepts the present that forgot home.
  bool reset_home_ = false;
  OrbAttention attention_;
  OrbVoiceSnapshot voice_;
  bool window_wanted_ = false;
  bool window_acquired_ = false;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_ORB_SESSION_H_
