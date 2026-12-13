// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/contextual_assist_dom.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "extensions/buildflags/buildflags.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/scheme_host_port.h"
#include "url/url_constants.h"

#if BUILDFLAG(ENABLE_EXTENSIONS)
#include "extensions/common/extension_urls.h"
#endif

namespace magican::menus {

namespace {

// Delivers the first of the script's answer and the timeout; drops the
// other. UI thread only, so a plain ref count is enough.
class FirstAnswer : public base::RefCounted<FirstAnswer> {
 public:
  FirstAnswer(FrameAnswerCallback callback,
              base::RepeatingCallback<bool()> still_valid)
      : callback_(std::move(callback)), still_valid_(std::move(still_valid)) {}
  FirstAnswer(const FirstAnswer&) = delete;
  FirstAnswer& operator=(const FirstAnswer&) = delete;

  bool IsCurrent() const {
    return callback_ && (!still_valid_ || still_valid_.Run());
  }

  void Deliver(std::optional<base::DictValue> answer) {
    if (!callback_) {
      return;
    }
    if (!IsCurrent()) {
      answer.reset();
    }
    std::move(callback_).Run(std::move(answer));
  }

 private:
  friend class base::RefCounted<FirstAnswer>;
  ~FirstAnswer() = default;

  FrameAnswerCallback callback_;
  const base::RepeatingCallback<bool()> still_valid_;
};

void OnScriptResult(scoped_refptr<FirstAnswer> first, base::Value result) {
  if (!first->IsCurrent()) {
    first->Deliver(std::nullopt);
    return;
  }
  // The content script's callers kept only `response?.ok` answers
  // (contextual_assist_background.js:46, contextual_assist_menu.js:204).
  if (!result.is_dict() || result.GetDict().FindBool("ok") != true) {
    first->Deliver(std::nullopt);
    return;
  }
  first->Deliver(std::move(result).TakeDict());
}

// Collects one answer per frame and reports the answered ones in frame
// order once every frame has answered or timed out.
class FrameAnswers : public base::RefCounted<FrameAnswers> {
 public:
  FrameAnswers(std::vector<int> frame_ids,
               int focused_frame_id,
               ProbeFramesCallback callback,
               base::RepeatingCallback<bool()> still_valid)
      : frame_ids_(std::move(frame_ids)),
        focused_frame_id_(focused_frame_id),
        answers_(frame_ids_.size()),
        remaining_(frame_ids_.size()),
        callback_(std::move(callback)),
        still_valid_(std::move(still_valid)) {}
  FrameAnswers(const FrameAnswers&) = delete;
  FrameAnswers& operator=(const FrameAnswers&) = delete;

  void Set(size_t index, std::optional<base::DictValue> answer) {
    if (!callback_) {
      return;
    }
    if (!still_valid_.Run()) {
      answers_.clear();
      std::move(callback_).Run({}, false);
      return;
    }
    if (answer) {
      answer->Set("frameId", frame_ids_[index]);
      if (frame_ids_[index] == focused_frame_id_) {
        answer->Set("focusedFrame", true);
      }
    }
    answers_[index] = std::move(answer);
    if (--remaining_ > 0) {
      return;
    }
    bool complete = true;
    std::vector<base::DictValue> answered;
    for (std::optional<base::DictValue>& slot : answers_) {
      if (slot) {
        answered.push_back(std::move(*slot));
      } else {
        complete = false;
      }
    }
    std::move(callback_).Run(std::move(answered), complete);
  }

 private:
  friend class base::RefCounted<FrameAnswers>;
  ~FrameAnswers() = default;

  const std::vector<int> frame_ids_;
  const int focused_frame_id_;
  std::vector<std::optional<base::DictValue>> answers_;
  size_t remaining_;
  ProbeFramesCallback callback_;
  const base::RepeatingCallback<bool()> still_valid_;
};

bool IsState(const base::DictValue& answer, std::string_view state) {
  const std::string* value = answer.FindString("state");
  return value && *value == state;
}

bool IsTrue(const base::DictValue& answer, std::string_view key) {
  return answer.FindBool(key).value_or(false);
}

// The frame id the extension saw from webNavigation.getAllFrames:
// ExtensionApiFrameIdMap::GetFrameId (extension_api_frame_id_map.cc:77-85),
// 0 for the primary main frame, else the frame tree node id.
int ExtensionFrameId(content::RenderFrameHost* frame) {
  return frame->IsInPrimaryMainFrame() ? 0
                                       : frame->GetFrameTreeNodeId().value();
}

}  // namespace

bool IsScriptableUrl(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile();
}

bool IsWebstorePage(const GURL& url) {
#if BUILDFLAG(ENABLE_EXTENSIONS)
  return extension_urls::IsWebstoreDomain(url);
#else
  return false;
#endif
}

bool IsScriptableFrame(const content::RenderFrameHost& frame) {
  const GURL& url = frame.GetLastCommittedURL();
  if (IsScriptableUrl(url)) {
    return !IsWebstorePage(url);
  }
  if (!url.SchemeIs(url::kAboutScheme) && !url.SchemeIs(url::kDataScheme) &&
      !url.SchemeIsBlob() && !url.SchemeIsFileSystem()) {
    return false;
  }
  const url::SchemeHostPort& tuple =
      frame.GetLastCommittedOrigin().GetTupleOrPrecursorTupleIfOpaque();
  const std::string& scheme = tuple.scheme();
  if (scheme != url::kHttpScheme && scheme != url::kHttpsScheme &&
      scheme != url::kFileScheme) {
    return false;
  }
  return !IsWebstorePage(tuple.GetURL());
}

std::string BoundedPageText(const std::optional<base::DictValue>& answer) {
  const std::string* text = answer ? answer->FindString("pageText") : nullptr;
  return text ? std::string(base::TruncateUTF8ToByteSize(*text,
                                                         kMaxPageTextBytes))
              : std::string();
}

void RunAssistScriptInFrame(content::RenderFrameHost* frame,
                            AssistScript which,
                            base::TimeDelta timeout,
                            FrameAnswerCallback callback,
                            base::RepeatingCallback<bool()> still_valid) {
  if (auto* contents =
          frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr) {
    still_valid = base::BindRepeating(
        [](const scoped_refptr<NoAiCancellation>& privacy,
           const base::RepeatingCallback<bool()>& valid) {
          return !privacy->data.IsSet() && (!valid || valid.Run());
        },
        GetNoAiCancellation(contents->GetOutermostWebContents()),
        std::move(still_valid));
  }
  auto first = base::MakeRefCounted<FirstAnswer>(std::move(callback),
                                                 std::move(still_valid));
  scoped_refptr<base::SequencedTaskRunner> runner =
      base::SequencedTaskRunner::GetCurrentDefault();
  if (!first->IsCurrent() || !frame || !frame->IsRenderFrameLive() ||
      !IsScriptableFrame(*frame)) {
    runner->PostTask(FROM_HERE,
                     base::BindOnce(&FirstAnswer::Deliver, first,
                                    std::optional<base::DictValue>()));
    return;
  }
  runner->PostDelayedTask(FROM_HERE,
                          base::BindOnce(&FirstAnswer::Deliver, first,
                                         std::optional<base::DictValue>()),
                          timeout);
  frame->ExecuteJavaScriptInIsolatedWorld(
      BuildContextualAssistScript(which),
      base::BindOnce(&OnScriptResult, first),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void ProbeAllFrames(content::WebContents* contents,
                    base::RepeatingCallback<bool()> still_valid,
                    ProbeFramesCallback callback) {
  // chrome.webNavigation.getAllFrames lists the tab's frames, main frame
  // first (contextual_assist_background.js:26-37). ForEachRenderFrameHost
  // walks the same tree from the main frame down.
  // Inner WebContents (guest views) are other "tabs" to the extension API,
  // so their frames are skipped.
  using Action = content::RenderFrameHost::FrameIterationAction;
  std::vector<content::RenderFrameHost*> frames;
  contents->GetPrimaryMainFrame()->ForEachRenderFrameHostWithAction(
      [contents, &frames](content::RenderFrameHost* frame) {
        if (content::WebContents::FromRenderFrameHost(frame) != contents) {
          return Action::kSkipChildren;
        }
        if (frame->IsRenderFrameLive() && IsScriptableFrame(*frame)) {
          frames.push_back(frame);
        }
        return Action::kContinue;
      });
  if (frames.empty()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(std::move(callback), std::vector<base::DictValue>(),
                       false));
    return;
  }
  content::RenderFrameHost* focused = contents->GetFocusedFrame();
  const bool focused_probed =
      focused &&
      content::WebContents::FromRenderFrameHost(focused) == contents &&
      focused->IsRenderFrameLive() && IsScriptableFrame(*focused);
  const int focused_id = focused_probed ? ExtensionFrameId(focused) : -1;
  std::vector<int> frame_ids;
  for (content::RenderFrameHost* frame : frames) {
    frame_ids.push_back(ExtensionFrameId(frame));
  }
  auto answers = base::MakeRefCounted<FrameAnswers>(
      std::move(frame_ids), focused_id, std::move(callback), still_valid);
  for (size_t index = 0; index < frames.size(); ++index) {
    RunAssistScriptInFrame(
        frames[index], AssistScript::kProbe, kFrameAnswerTimeout,
        base::BindOnce(&FrameAnswers::Set, answers, index), still_valid);
  }
}

int ProbeRank(const base::DictValue& answer) {
  if (!IsTrue(answer, "eligible")) {
    return 0;
  }
  if (IsState(answer, "selection-field")) {
    return 40;
  }
  if (IsState(answer, "selection")) {
    return 35;
  }
  if (IsTrue(answer, "hasSelection")) {
    return 30;
  }
  if (IsState(answer, "draft")) {
    return 20;
  }
  if (IsTrue(answer, "isWritable")) {
    return 15;
  }
  return 1;
}

const base::DictValue* BestProbe(const std::vector<base::DictValue>& answers) {
  const base::DictValue* best = nullptr;
  int best_rank = -1;
  for (const base::DictValue& answer : answers) {
    const int rank = ProbeRank(answer);
    if (rank > best_rank) {
      best = &answer;
      best_rank = rank;
    }
  }
  return best;
}

std::string SummarizeIneligible(const std::vector<base::DictValue>& answers,
                                bool complete) {
  for (const base::DictValue& answer : answers) {
    const std::string* reason = answer.FindString("reason");
    if (reason && (*reason == "secure" || *reason == "secure_field")) {
      return "secure_field";
    }
  }
  // A missing frame is not an explicit non-secure verdict. `none` is that
  // verdict only when every requested frame answered and the focused
  // frame's own answer is one of them.
  if (!complete || answers.empty()) {
    return "content_script_unavailable";
  }
  bool focused_clear = false;
  for (const base::DictValue& answer : answers) {
    if (answer.FindBool("eligible").value_or(false)) {
      return "content_script_unavailable";
    }
    const std::string* reason = answer.FindString("reason");
    if (!reason || reason->empty() || *reason == "secure" ||
        *reason == "secure_field") {
      return "content_script_unavailable";
    }
    if (answer.FindBool("secure").value_or(false)) {
      return "content_script_unavailable";
    }
    if (answer.FindBool("focusedFrame").value_or(false)) {
      focused_clear = true;
    }
  }
  if (!focused_clear) {
    return "content_script_unavailable";
  }
  return "no_eligible_dom_context";
}

}  // namespace magican::menus
