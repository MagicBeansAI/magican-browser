// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_HUD_WINDOW_H_
#define CHROME_BROWSER_MAGICAN_SHELL_HUD_WINDOW_H_

#include <string>

namespace magican::shell {

// The conversation the HUD is bound to. `thread_id` is a token.
// `session_id` may be empty; an empty id still has to match exactly.
struct HudScope {
  std::string thread_id;
  std::string session_id;

  // The tray and the quick box: thread "desktop-general", no session.
  static HudScope Desktop();
};

// What the browser asks the signed overlay to show. Lane H creates that
// window. This slice only records the request.
struct HudPresentation {
  bool visible = false;
  bool expanded = false;
  bool file_picker_open = false;
  std::string thread_id;
  std::string session_id;
  std::string selected_execution_id;
};

// Production acquisition waits on lane H. Acquire updates one window; it
// is not a refcount. Release runs once, when the session hides.
class HudWindowAcquisition {
 public:
  virtual ~HudWindowAcquisition();

  // False when no signed window was acquired. The quick box is separate.
  virtual bool Acquire(const HudPresentation& presentation) = 0;
  virtual void Release() = 0;
};

// Records the request and declines the signed window. It does not create
// an NSPanel and it does not call the supervisor.
class StubHudWindowAcquisition : public HudWindowAcquisition {
 public:
  StubHudWindowAcquisition();
  ~StubHudWindowAcquisition() override;

  bool Acquire(const HudPresentation& presentation) override;
  void Release() override;

  int acquire_count() const { return acquire_count_; }
  int release_count() const { return release_count_; }
  const HudPresentation& last() const { return last_; }

 private:
  int acquire_count_ = 0;
  int release_count_ = 0;
  HudPresentation last_;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_HUD_WINDOW_H_
