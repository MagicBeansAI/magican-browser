// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_

#include "chrome/browser/magican/helpers/assist_bridge.h"

namespace magican::helpers {

// Issue a strict foreground probe before opening the helper menu. Only an
// eligible result can be used for Generate.
void ProbeAssistForPresentation(AssistReply reply);

// Runs on the browser UI sequence. The helper never supplies the probe,
// network destination, or credentials.
void RunAssistGenerate(base::DictValue probe,
                       std::string action_id,
                       std::string personality,
                       std::string prompt,
                       AssistValidity still_current,
                       AssistReply reply);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_GENERATE_H_
