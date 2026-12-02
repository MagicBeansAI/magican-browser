// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_SNAPSHOT_STRUCTURE_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_SNAPSHOT_STRUCTURE_H_

#include <optional>
#include <string_view>

#include "base/values.h"

namespace magican::automation {

// The browser-owned registered read for version-1 structural snapshots.
std::u16string_view SnapshotStructureScript();

// The renderer protocol accepts only an enumerated role list and a truncation
// flag. Names, values, text and unrecognized response fields never pass it.
std::optional<base::DictValue> DecodeSnapshotStructure(base::Value value);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_SNAPSHOT_STRUCTURE_H_
