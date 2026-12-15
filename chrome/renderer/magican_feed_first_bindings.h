// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_RENDERER_MAGICAN_FEED_FIRST_BINDINGS_H_
#define CHROME_RENDERER_MAGICAN_FEED_FIRST_BINDINGS_H_

#include <string>

#include "base/memory/weak_ptr.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_feed_first.mojom.h"
#include "content/public/renderer/render_frame_observer.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "base/memory/raw_ptr.h"
#include "v8/include/v8-forward.h"
#include "v8/include/v8-persistent-handle.h"
#include "v8/include/v8-promise.h"

namespace content {
class RenderFrame;
}

namespace gin {
class Arguments;
}

namespace magican {

// Installs window.magicanHost.feedFirst and authRetirement. On Mac the
// settings binder owns magicanHost for /home, /feed, settings and setup, so
// those pages copy the functions into that object before it is frozen.
class FeedFirstBindings final : public content::RenderFrameObserver,
                                public chrome::mojom::MagicanFeedFirstClient {
 public:
  explicit FeedFirstBindings(content::RenderFrame* frame);
  ~FeedFirstBindings() override;

  static FeedFirstBindings* From(content::RenderFrame* frame);

  // Fills the values SettingsBindings freezes onto magicanHost. Null when
  // this document is not admitted. Sync; call only from a mojo reply, not
  // from inside browser-side commit.
  void CopyHostValues(v8::Local<v8::Context> context,
                      v8::Local<v8::Value>* feed_first,
                      v8::Local<v8::Value>* auth_retirement);

 private:
  void DidCreateScriptContext(v8::Local<v8::Context> context,
                              int32_t world_id) override;
  void WillReleaseScriptContext(v8::Local<v8::Context> context,
                                int32_t world_id) override;
  void OnDestruct() override;

  void OnAttach(bool surface, bool feed_first);
  // `freeze_host` is false when SettingsBindings still has to add its methods.
  // The page's load gate reads magicanHost before those replies return.
  void InstallOwnHost(bool include_feed, bool freeze_host);
  bool MakeObjects(v8::Local<v8::Context> context,
                   bool include_feed,
                   bool freeze_host,
                   v8::Local<v8::Value>* feed_first,
                   v8::Local<v8::Value>* auth_retirement,
                   v8::Local<v8::Value>* host);
  void Dispatch(const std::u16string& script);

  void Read(gin::Arguments* arguments);
  bool EnsureStudioReplyRemote();
  void FocusStudioReply(gin::Arguments* arguments);
  void TransferStudioDraft(gin::Arguments* arguments);
  void PickStudioPreviewElement(gin::Arguments* arguments);
  void AllowsSaved(gin::Arguments* arguments);
  void ClaimLaunch(gin::Arguments* arguments);
  void SignOut(bool logout, gin::Arguments* arguments);
  void SignOutDone(v8::Global<v8::Promise::Resolver> resolver,
                   chrome::mojom::StartupRetirementResult result);
  void RetireCredential(gin::Arguments* arguments);
  void Retry(gin::Arguments* arguments);
  void FocusAddressBar(gin::Arguments* arguments);
  void FocusComposerBar(gin::Arguments* arguments);
  void OpenFloorDraft(gin::Arguments* arguments);
  void OpenFloorLinkDraft(gin::Arguments* arguments);
  void FocusRunBar(gin::Arguments* arguments);
  void BrowseWelcomeTab(gin::Arguments* arguments);
  void ReturnToWelcomeStage(gin::Arguments* arguments);
  void ResolveBoolean(v8::Global<v8::Promise::Resolver> resolver, bool accepted);
  void ReadWelcomeCompletion(gin::Arguments* arguments);
  void QueueRead(gin::Arguments* arguments);
  void QueueEnqueue(gin::Arguments* arguments);
  void QueueInspect(gin::Arguments* arguments);
  void QueueCancel(gin::Arguments* arguments);
  void QueueBind(gin::Arguments* arguments);
  void QueueRefreshSource(gin::Arguments* arguments);
  void QueueClaim(gin::Arguments* arguments);
  void ResolveJson(v8::Global<v8::Promise::Resolver> resolver,
                   const std::string& json);
  void QueueFinish(gin::Arguments* arguments);

  void ContextChanged() override;
  void AuthLost() override;

  bool installed_ = false;
  const raw_ptr<content::RenderFrame> frame_;
  mojo::Remote<chrome::mojom::MagicanFeedFirst> remote_;
  mojo::Remote<mojom::StudioReplyHost> studio_reply_;
  mojo::Receiver<chrome::mojom::MagicanFeedFirstClient> client_{this};
  v8::Global<v8::Context> context_;
  base::WeakPtrFactory<FeedFirstBindings> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_RENDERER_MAGICAN_FEED_FIRST_BINDINGS_H_
