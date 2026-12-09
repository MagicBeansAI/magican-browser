// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SHORTCUT_SUSPENSION_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SHORTCUT_SUSPENSION_H_

#include <vector>

namespace magican::helpers {

// The admitted Settings document that asked for shortcut capture.
// child_id comes from the frame's global id. It is not a process id.
struct ShortcutDocumentId {
  int child_id = 0;
  int frame_routing_id = 0;

  friend bool operator==(const ShortcutDocumentId&,
                         const ShortcutDocumentId&) = default;
};

// Shortcut capture belongs to each admitted Settings document. Releasing
// one document leaves every other holder suspended. `suspended()` stays
// true across a gesture-tap replacement so the new tap starts suspended.
class ShortcutSuspensions {
 public:
  ShortcutSuspensions();
  ~ShortcutSuspensions();

  // True when this document is the one that suspends the tap.
  bool Hold(ShortcutDocumentId document);
  // True when this document was the last holder and the tap should resume.
  bool Release(ShortcutDocumentId document);
  bool suspended() const;

 private:
  std::vector<ShortcutDocumentId> holders_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SHORTCUT_SUSPENSION_H_
