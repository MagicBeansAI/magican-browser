// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_DOM_H_
#define CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_DOM_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/menus/contextual_assist_script.h"

class GURL;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

// Runs the ported page script in a Chrome-internal isolated world, the
// native stand-in for the extension's content script and its messages
// (contextual_assist_background.js:39-50, contextual_assist_menu.js:195-208).
namespace magican::menus {

// How long one frame may take to answer, as the extension's probe allowed
// (contextual_assist_background.js:2).
inline constexpr base::TimeDelta kFrameAnswerTimeout = base::Milliseconds(650);

// A page-text read walks the whole document, so it gets longer than a probe.
inline constexpr base::TimeDelta kPageTextTimeout = base::Seconds(2);

// The most page text, in UTF-8 bytes, that leaves the page script's frame
// answer. It equals the engine's fingerprint window (page_key/text_print.rs
// MAX_TEXT_BYTES), so nothing past it could be read anyway.
inline constexpr size_t kMaxPageTextBytes = 64 * 1024;

using FrameAnswerCallback =
    base::OnceCallback<void(std::optional<base::DictValue>)>;

// Whether the extension's content script ran in a document at `url`: its
// <all_urls> pattern covers http, https and file.
bool IsScriptableUrl(const GURL& url);

// Whether `url` is a Chrome Web Store page, which no extension may script or
// capture (ChromeExtensionsClient::IsScriptableURL,
// chrome_extensions_client.cc:154-165; PermissionsData::IsRestrictedUrl).
bool IsWebstorePage(const GURL& url);

// Whether it ran in `frame`: a scriptable URL, or, through
// match_origin_as_fallback (manifest.json:60), an about:, data:, blob: or
// filesystem: document whose origin, or the origin that created it, is
// http, https or file. An about:blank rich-text editor frame is one. Never
// a Web Store page, by URL or by that origin.
bool IsScriptableFrame(const content::RenderFrameHost& frame);

// The `pageText` of a kPageText answer, cut to kMaxPageTextBytes on a
// character boundary. Empty when `answer` is absent or has no string text.
std::string BoundedPageText(const std::optional<base::DictValue>& answer);

// Runs `which` in `frame`. Answers once, on a later task: the script's
// object if it has `ok: true`, otherwise std::nullopt (no frame, a frame
// IsScriptableFrame() refuses, a script error, or no answer within
// `timeout`), as the extension's sendMessage answered null.
void RunAssistScriptInFrame(content::RenderFrameHost* frame,
                            AssistScript which,
                            base::TimeDelta timeout,
                            FrameAnswerCallback callback,
                            base::RepeatingCallback<bool()> still_valid = {});

// The bool is true only when every probed frame returned a dict. A timeout
// or a script failure is false, and those frames are absent from the vector.
using ProbeFramesCallback =
    base::OnceCallback<void(std::vector<base::DictValue>, bool complete)>;

// Probes every live frame of `contents` the content script would have run
// in, each within kFrameAnswerTimeout, and answers with the frames that
// answered, in frame order (the main frame first). Each answer carries
// `frameId` as the extension API numbered it: 0 for the main frame, else the
// frame tree node id.
void ProbeAllFrames(content::WebContents* contents,
                    base::RepeatingCallback<bool()> still_valid,
                    ProbeFramesCallback callback);

// contextual_assist_background.js:52-60.
int ProbeRank(const base::DictValue& answer);

// The answer with the highest rank; the earlier one wins a tie, as the
// extension's stable sort did (:107-110). Null when `answers` is empty.
const base::DictValue* BestProbe(const std::vector<base::DictValue>& answers);

// `complete` is false when any probed frame did not answer. Screen fallback
// also needs the focused frame's own explicit non-secure answer. A frame
// that was not probed does not supply that answer.
std::string SummarizeIneligible(const std::vector<base::DictValue>& answers,
                                bool complete = true);

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_CONTEXTUAL_ASSIST_DOM_H_
