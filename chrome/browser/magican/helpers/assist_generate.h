// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_

#include <optional>
#include <string_view>

#include "base/functional/function_ref.h"
#include "base/values.h"
#include "chrome/browser/magican/common/contextual_assist_target.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"

namespace magican::helpers {

// Redeem the native menu's probe on the UI sequence. The admitted document
// becomes current only after the helper acknowledges the queued open.
bool AdmitAssistMenuProbe(
    std::string_view token,
    base::FunctionRef<bool(base::DictValue, base::DictValue,
                           base::OnceClosure)> admit);

// The states list, or nullopt when the fetch fails. Timeout is 1500 ms.
// Assist being disabled does not refuse this read. The session is the one
// action submissions already use.
std::optional<base::ListValue> FetchAssistActionCatalog();

// The panel exposes just the personality identifiers and a note-save receipt.
// The caller supplies an engine/owner fence pinned to the helper attempt.
std::optional<base::DictValue> FetchAssistPersonalities(AssistValidity current);
std::optional<base::DictValue> SaveAssistSelection(
    base::DictValue selection, AssistValidity current);
void NotifyBrowserAssistExcerptSaved(const base::DictValue& probe,
                                     const std::string& excerpt_id);

// Catalog reads and action submissions use the same engine session.
using AssistFetch = base::RepeatingCallback<std::optional<base::DictValue>(
    std::string_view,
    std::optional<base::DictValue>)>;
using AssistStream = base::RepeatingCallback<std::optional<base::DictValue>(
    std::string_view,
    base::DictValue,
    AssistDraftDelta)>;
struct AssistConnection {
  AssistFetch fetch;
  AssistStream stream;
};

struct AssistGenerateServices {
  // Connect and fetch run on a blocking worker.
  base::OnceCallback<AssistConnection()> connect;
  base::OnceCallback<bool(const ContextualAssistCaptureTarget&)> is_current;
  base::OnceCallback<void(ContextualAssistCaptureTarget, AssistReply)> capture;
  AssistDraftDelta emit_draft_delta;
};

// Runs on the browser UI sequence. The helper never supplies the probe,
// network destination, or credentials.
void RunBrowserAssistGenerate(base::DictValue probe,
                              std::string action_id,
                              std::string personality,
                              std::string prompt,
                              AssistValidity still_current,
                              AssistDraftDelta emit_draft_delta,
                              AssistGenerateReply reply);

// Browser action pipeline. Its engine and capture boundaries are replaceable
// for the helper bridge fixture.
void RunAssistGenerate(AssistGenerateServices services,
                       base::DictValue probe,
                       std::string action_id,
                       std::string personality,
                       std::string prompt,
                       AssistValidity still_current,
                       AssistDraftDelta emit_draft_delta,
                       AssistGenerateReply reply);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
