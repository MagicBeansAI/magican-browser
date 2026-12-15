// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_FIRST_DROP_NOTE_SOURCE_H_
#define CHROME_BROWSER_MAGICAN_COMMON_FIRST_DROP_NOTE_SOURCE_H_

#include <string>

#include "base/types/expected.h"
#include "base/values.h"
#include "content/public/browser/weak_document_ptr.h"

class Profile;

namespace magican::welcome::first_drop {

// Registers one exact native-selected note for a First Drop request. The raw
// text is returned only for its scoped POST; the profile store retains its
// digest and live document binding for the engine's verified Main check.
base::expected<base::DictValue, std::string> BuildNoteQuizInput(
    Profile& profile,
    const base::DictValue& args,
    content::WeakDocumentPtr document,
    std::string text);
bool CheckNoteQuizSource(Profile& profile, const base::DictValue& params);

}  // namespace magican::welcome::first_drop

#endif  // CHROME_BROWSER_MAGICAN_COMMON_FIRST_DROP_NOTE_SOURCE_H_
