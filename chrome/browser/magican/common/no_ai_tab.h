// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_NO_AI_TAB_H_
#define CHROME_BROWSER_MAGICAN_COMMON_NO_AI_TAB_H_

#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback_forward.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/atomic_flag.h"

class GURL;
class Profile;

namespace content {
class WebContents;
}

namespace magican {

// Browser-only privacy state. Incognito and regular tabs use the same
// predicate.
bool NoAiTab(const content::WebContents* contents);
void SetNoAiTab(content::WebContents* contents, bool enabled);
void InitializeNoAiTab(content::WebContents* contents);

// Held by pending work. One flip permanently cancels all existing tokens.
using NoAiCancellation = base::RefCountedData<base::AtomicFlag>;
scoped_refptr<NoAiCancellation> GetNoAiCancellation(
    content::WebContents* contents);
// For a payload containing several tabs or whose exact source is not pinned.
scoped_refptr<NoAiCancellation> GetNoAiSnapshotCancellation();
void InheritNoAiTab(const content::WebContents* opener,
                    content::WebContents* contents);
void CopyNoAiTabState(const content::WebContents* old_contents,
                      content::WebContents* new_contents);

using NoAiTabChanged =
    base::RepeatingCallback<void(base::WeakPtr<content::WebContents>)>;
base::CallbackListSubscription ObserveNoAiTabChanges(NoAiTabChanged callback);

inline constexpr char kNoAiTabSessionKey[] = "magican.no_ai";
std::string_view NoAiTabSessionValue(const content::WebContents* contents);
void RestoreNoAiTabSessionValue(content::WebContents* contents,
                                std::string_view value);

bool CanChangeNoAiSiteRule(content::WebContents* contents);
bool HasNoAiSiteRule(content::WebContents* contents);
void ToggleNoAiSiteRule(content::WebContents* contents);
bool SetNoAiSiteRule(Profile& profile, const GURL& url, bool enabled);

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_COMMON_NO_AI_TAB_H_
