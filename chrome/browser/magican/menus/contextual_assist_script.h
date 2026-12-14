// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_SCRIPT_H_
#define CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_SCRIPT_H_

#include <string>

namespace magican::menus {

enum class AssistScript {
  // contextual_assist_context.js probeContextualAssist(): eligibility of the
  // frame's focused element or selection, lengths only, no text.
  kProbe,
  // contextualAssistContext(): the selection or the writable field's text,
  // capped at 50 000 characters, never a secure field's.
  kContext,
  // The action's selection only. Never reads an unselected draft.
  kSelection,
  // Same-origin page metadata hints. No body text or form values.
  kPageMetadata,
  // The front frame's visible plain text for the page-key fingerprint. Skips
  // hidden nodes, form controls, editable regions and private containers;
  // capped at 40 000 characters. Only the composer host runs it, and only
  // behind the device-local opt-in.
  kPageText,
  // Only the stop count from an explicit, bounded itinerary.
  kGlanceRouteEvidence,
  // Bounded local article reading estimate. Returns a number only.
  kArticleReadingTime,
};

// The page side of the extension's contextual assist
// (magicutor/extension/contextual_assist_context.js:2-325, revision
// e568fdd8e) as one expression. Run in an isolated world, its completion
// value is the object the content script answered with.
std::u16string BuildContextualAssistScript(AssistScript which);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_SCRIPT_H_
