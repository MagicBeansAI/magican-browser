// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/rendering_probe.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

namespace magican::automation {

namespace {

// Both steps, plus the frame wait, normally take about 1.5 s. A frame that
// never answers (a hung renderer) leaves the probe inconclusive after this.
constexpr base::TimeDelta kProbeTimeout = base::Seconds(5);

// Step 1: "hidden" if the page is hidden; otherwise asks for a frame that
// marks this probe's record as drawn, and answers "armed". The record lives
// on this isolated world's own global, which the page cannot see; a new
// document has a new global without it.
std::u16string ArmScript(const std::string& nonce) {
  return base::UTF8ToUTF16(base::StrCat(
      {"(() => {"
       "  if (document.visibilityState !== 'visible') return 'hidden';"
       "  const probe = {nonce: '",
       nonce,
       "', doc: document, drew: false};"
       "  window.__magicanRenderingProbe = probe;"
       "  requestAnimationFrame(() => { probe.drew = true; });"
       "  return 'armed';"
       "})()"}));
}

// Step 2: true or false for this probe's record, null if the document
// changed. The document is compared too: a window that keeps its global
// for a new document (an initial blank popup navigating same-origin) keeps
// the record.
std::u16string ReadScript(const std::string& nonce) {
  return base::UTF8ToUTF16(
      base::StrCat({"(p => p && p.nonce === '", nonce,
                    "' && p.doc === document ? p.drew : null)"
                    "(window.__magicanRenderingProbe)"}));
}

// Delivers the first answer only: a script's reply, or the timeout.
class ProbeAnswer : public base::RefCounted<ProbeAnswer> {
 public:
  explicit ProbeAnswer(base::OnceCallback<void(RenderingProbeResult)> done)
      : done_(std::move(done)) {}
  ProbeAnswer(const ProbeAnswer&) = delete;
  ProbeAnswer& operator=(const ProbeAnswer&) = delete;

  void Deliver(RenderingProbeResult result) {
    if (done_) {
      std::move(done_).Run(result);
    }
  }

 private:
  friend class base::RefCounted<ProbeAnswer>;
  ~ProbeAnswer() = default;

  base::OnceCallback<void(RenderingProbeResult)> done_;
};

// The frame, if it is still the active primary main frame it was.
content::RenderFrameHost* SameFrame(content::GlobalRenderFrameHostId id) {
  content::RenderFrameHost* frame = content::RenderFrameHost::FromID(id);
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsActive() ||
      !frame->IsInPrimaryMainFrame()) {
    return nullptr;
  }
  return frame;
}

void OnRead(scoped_refptr<ProbeAnswer> answer, base::Value drew) {
  if (!drew.is_bool()) {
    answer->Deliver(RenderingProbeResult::kInconclusive);
    return;
  }
  answer->Deliver(drew.GetBool() ? RenderingProbeResult::kRenders
                                 : RenderingProbeResult::kNoFrame);
}

void Read(scoped_refptr<ProbeAnswer> answer,
          content::GlobalRenderFrameHostId frame_id,
          const std::string& nonce) {
  content::RenderFrameHost* frame = SameFrame(frame_id);
  if (!frame) {
    answer->Deliver(RenderingProbeResult::kInconclusive);
    return;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(ReadScript(nonce),
                                          base::BindOnce(&OnRead, answer),
                                          ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void OnArmed(scoped_refptr<ProbeAnswer> answer,
             content::GlobalRenderFrameHostId frame_id,
             const std::string& nonce,
             base::Value armed) {
  if (!armed.is_string()) {
    answer->Deliver(RenderingProbeResult::kInconclusive);
    return;
  }
  if (armed.GetString() == "hidden") {
    answer->Deliver(RenderingProbeResult::kHidden);
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&Read, answer, frame_id, nonce),
      kRenderingProbeFrameWait);
}

}  // namespace

void ProbeRendering(content::WebContents* contents,
                    base::OnceCallback<void(RenderingProbeResult)> done) {
  auto answer = base::MakeRefCounted<ProbeAnswer>(std::move(done));
  scoped_refptr<base::SequencedTaskRunner> runner =
      base::SequencedTaskRunner::GetCurrentDefault();
  content::RenderFrameHost* frame =
      contents && !contents->IsLoading()
          ? SameFrame(contents->GetPrimaryMainFrame()->GetGlobalId())
          : nullptr;
  if (!frame) {
    // Still loading, or no live document: nothing to judge yet.
    runner->PostTask(FROM_HERE,
                     base::BindOnce(&ProbeAnswer::Deliver, answer,
                                    RenderingProbeResult::kInconclusive));
    return;
  }
  runner->PostDelayedTask(FROM_HERE,
                          base::BindOnce(&ProbeAnswer::Deliver, answer,
                                         RenderingProbeResult::kInconclusive),
                          kProbeTimeout);
  const std::string nonce = base::NumberToString(base::RandUint64());
  frame->ExecuteJavaScriptInIsolatedWorld(
      ArmScript(nonce),
      base::BindOnce(&OnArmed, answer, frame->GetGlobalId(), nonce),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

}  // namespace magican::automation
