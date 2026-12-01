// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/rendering_probe.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

namespace magican::automation {

namespace {

// Step 1: false if the page is hidden; otherwise asks for a frame that sets
// the flag, and answers true. The flag lives on this isolated world's own
// global, which the page cannot see.
constexpr char16_t kArmScript[] =
    u"(() => {"
    u"  const w = window;"
    u"  w.__magicanRenderingProbe = false;"
    u"  if (document.visibilityState !== 'visible') return false;"
    u"  requestAnimationFrame(() => { w.__magicanRenderingProbe = true; });"
    u"  return true;"
    u"})()";

// Step 2: whether that frame was drawn.
constexpr char16_t kReadScript[] = u"window.__magicanRenderingProbe === true";

// Both steps, plus the frame wait, normally take about 1.5 s. A frame that
// never answers (a hung renderer) fails the probe after this.
constexpr base::TimeDelta kProbeTimeout = base::Seconds(5);

// Delivers the first answer only: a script's reply, or the timeout.
class ProbeAnswer : public base::RefCounted<ProbeAnswer> {
 public:
  explicit ProbeAnswer(base::OnceCallback<void(bool)> done)
      : done_(std::move(done)) {}
  ProbeAnswer(const ProbeAnswer&) = delete;
  ProbeAnswer& operator=(const ProbeAnswer&) = delete;

  void Deliver(bool renders) {
    if (done_) {
      std::move(done_).Run(renders);
    }
  }

 private:
  friend class base::RefCounted<ProbeAnswer>;
  ~ProbeAnswer() = default;

  base::OnceCallback<void(bool)> done_;
};

bool IsTrue(const base::Value& value) {
  return value.is_bool() && value.GetBool();
}

void OnRead(scoped_refptr<ProbeAnswer> answer, base::Value value) {
  answer->Deliver(IsTrue(value));
}

void Read(scoped_refptr<ProbeAnswer> answer,
          content::GlobalRenderFrameHostId frame_id) {
  content::RenderFrameHost* frame = content::RenderFrameHost::FromID(frame_id);
  if (!frame || !frame->IsRenderFrameLive()) {
    answer->Deliver(false);
    return;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(kReadScript,
                                          base::BindOnce(&OnRead, answer),
                                          ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void OnArmed(scoped_refptr<ProbeAnswer> answer,
             content::GlobalRenderFrameHostId frame_id,
             base::Value visible) {
  if (!IsTrue(visible)) {
    answer->Deliver(false);
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&Read, answer, frame_id),
      kRenderingProbeFrameWait);
}

}  // namespace

void ProbeRendering(content::WebContents* contents,
                    base::OnceCallback<void(bool)> done) {
  auto answer = base::MakeRefCounted<ProbeAnswer>(std::move(done));
  scoped_refptr<base::SequencedTaskRunner> runner =
      base::SequencedTaskRunner::GetCurrentDefault();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive()) {
    runner->PostTask(FROM_HERE,
                     base::BindOnce(&ProbeAnswer::Deliver, answer, false));
    return;
  }
  runner->PostDelayedTask(FROM_HERE,
                          base::BindOnce(&ProbeAnswer::Deliver, answer, false),
                          kProbeTimeout);
  frame->ExecuteJavaScriptInIsolatedWorld(
      kArmScript, base::BindOnce(&OnArmed, answer, frame->GetGlobalId()),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

}  // namespace magican::automation
