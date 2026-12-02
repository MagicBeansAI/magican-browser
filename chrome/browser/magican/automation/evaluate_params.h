// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_EVALUATE_PARAMS_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_EVALUATE_PARAMS_H_

#include "base/values.h"

namespace magican::automation {

// Port of magicutor/extension/runtime_evaluate.js (spec DM7, SD4). Code that
// declares (`const`, `let`, `class`) or awaits at its top level runs in REPL
// mode; an IIFE whose body awaits is made async. Returns the params to send.
base::DictValue PrepareEvaluateParams(const base::DictValue& params);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_EVALUATE_PARAMS_H_
