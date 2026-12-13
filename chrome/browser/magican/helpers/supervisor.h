// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_

#include <memory>
#include <optional>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/values.h"
#include "chrome/browser/magican/helpers/shortcut_suspension.h"
#include "ui/base/accelerators/accelerator.h"

namespace magican::helpers {

// Lives on the browser UI sequence and stops before ThreadPool shutdown.
class Supervisor {
 public:
  static std::unique_ptr<Supervisor> MaybeStart();
  // The UI sequence's live supervisor. Null when no helper attempt exists.
  static Supervisor* Get();
  // Fixed bundled wake-model location, independent of whether wake is armed.
  static base::FilePath PackagedWakeModelDirectory();
  // macOS only. An empty accelerator clears the binding, while nullopt
  // reports a malformed saved chord. Recording suspends every composer chord.
  using ComposerShortcutObserver =
      base::RepeatingCallback<void(std::optional<ui::Accelerator>, bool)>;
  static void SetComposerShortcutObserver(ComposerShortcutObserver observer);
  virtual ~Supervisor() = default;

  // UI-sequence surface for the trusted This Mac hotkey settings.
  virtual base::DictValue GetGestureMapping() const = 0;
  virtual const char* OrbUnavailableReason() const = 0;
  // Suspends the Option tap for `document`. A false from another document
  // does not resume it. Replacing the tap keeps a holder that remains.
  virtual void SetShortcutRecording(bool recording,
                                    ShortcutDocumentId document) = 0;
  virtual void SetTutorAudioFocus(bool active) = 0;
  virtual bool RecordingTestInFlight() const = 0;
  // False when a test is already waiting. `done` is left in place then.
  // A started test runs `done` on the UI sequence.
  virtual bool StartRecordingTest(
      base::OnceCallback<void(base::DictValue)>* done) = 0;
 protected:
  Supervisor() = default;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_
