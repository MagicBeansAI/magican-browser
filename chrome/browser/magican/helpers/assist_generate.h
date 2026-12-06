// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_

#include <string_view>

#include "base/functional/function_ref.h"
#include "chrome/browser/magican/common/contextual_assist_target.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"

namespace magican::helpers {

// Redeem the native menu's probe on the UI sequence. The admitted document
// becomes current only after the helper acknowledges the queued open.
bool AdmitAssistMenuProbe(
    std::string_view token,
    base::FunctionRef<bool(base::DictValue, base::DictValue,
                           base::OnceClosure)> admit);

// Catalog reads and action submissions use the same engine session.
using AssistFetch = base::RepeatingCallback<std::optional<base::DictValue>(
    std::string_view,
    std::optional<base::DictValue>)>;

struct AssistGenerateServices {
  // Connect and fetch run on a blocking worker.
  base::OnceCallback<AssistFetch()> connect;
  base::OnceCallback<bool(const ContextualAssistCaptureTarget&)> is_current;
  base::OnceCallback<void(ContextualAssistCaptureTarget, AssistReply)> capture;
};

// Runs on the browser UI sequence. The helper never supplies the probe,
// network destination, or credentials.
void RunBrowserAssistGenerate(base::DictValue probe,
                              std::string action_id,
                              std::string personality,
                              std::string prompt,
                              AssistValidity still_current,
                              AssistReply reply);

// Browser action pipeline. Its engine and capture boundaries are replaceable
// for the helper bridge fixture.
void RunAssistGenerate(AssistGenerateServices services,
                       base::DictValue probe,
                       std::string action_id,
                       std::string personality,
                       std::string prompt,
                       AssistValidity still_current,
                       AssistReply reply);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
