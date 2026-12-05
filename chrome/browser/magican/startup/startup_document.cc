// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_document.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "crypto/hash.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

bool AllowDevOrigin() {
#if defined(OFFICIAL_BUILD)
  return false;
#else
  return true;
#endif
}

std::string ProfileStableId(const Profile& profile) {
  return base::HexEncodeLower(
      crypto::hash::Sha256(profile.GetPath().AsUTF8Unsafe()));
}

StartupDocument Describe(content::RenderFrameHost& frame) {
  StartupDocument document;
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  document.profile_key = reinterpret_cast<uintptr_t>(profile);
  // Non-regular profiles share the off-the-record rejection. Feed first v1
  // binds the regular profile only.
  document.off_the_record =
      !profile || profile->IsOffTheRecord() || !profile->IsRegularProfile();
  document.primary_main_frame = frame.IsInPrimaryMainFrame();
  if (content::WebContents* contents =
          content::WebContents::FromRenderFrameHost(&frame)) {
    document.visible = contents->GetVisibility() == content::Visibility::VISIBLE;
  }
  document.navigation_id = frame.GetNavigationId();
  document.origin = frame.GetLastCommittedOrigin().Serialize();
  const GURL& url = frame.GetLastCommittedURL();
  document.path = std::string(url.path());
  document.query = std::string(url.query());
  return document;
}

class FeedFirstDocument final
    : public content::DocumentService<chrome::mojom::MagicanFeedFirst> {
 public:
  FeedFirstDocument(
      content::RenderFrameHost& frame,
      mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver,
      base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key),
        profile_key_(reinterpret_cast<uintptr_t>(
            Profile::FromBrowserContext(frame.GetBrowserContext()))) {
    listener_ = GetStartupSession().AddListener(base::BindRepeating(
        &FeedFirstDocument::OnSession, weak_factory_.GetWeakPtr()));
  }

 private:
  ~FeedFirstDocument() override {
    weak_factory_.InvalidateWeakPtrs();
    if (listener_ != 0) {
      GetStartupSession().RemoveListener(listener_);
    }
  }

  StartupDocument Current() const { return Describe(render_frame_host()); }

  void OnSession(uintptr_t profile_key, bool auth_lost) {
    if (profile_key != profile_key_ || !client_.is_bound()) {
      return;
    }
    // SignOut, RetireCredential and Retry run on the UI thread while the
    // renderer is blocked in that call. Delivering here lets the page call
    // read() before this method returns, and the UI thread cannot answer.
    // The sync reply is written when this method returns; the event follows.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&FeedFirstDocument::DeliverSession,
                                  weak_factory_.GetWeakPtr(), auth_lost));
  }

  void DeliverSession(bool auth_lost) {
    if (!client_.is_bound()) {
      return;
    }
    if (auth_lost) {
      client_->AuthLost();
    }
    if (IsFeedFirstDocument(Current(), AllowDevOrigin())) {
      client_->ContextChanged();
    }
  }

  void Attach(mojo::PendingRemote<chrome::mojom::MagicanFeedFirstClient> client,
              AttachCallback reply) override {
    client_.reset();
    if (client) {
      client_.Bind(std::move(client));
    }
    const StartupDocument document = Current();
    std::move(reply).Run(IsStartupSurface(document, AllowDevOrigin()),
                         IsFeedFirstDocument(document, AllowDevOrigin()));
    if (IsFeedFirstDocument(document, AllowDevOrigin())) {
      StartOfflineGrantExchange(profile_key_);
    }
  }

  void Admit(AdmitCallback reply) override {
    const StartupDocument document = Current();
    std::move(reply).Run(IsStartupSurface(document, AllowDevOrigin()),
                         IsFeedFirstDocument(document, AllowDevOrigin()));
  }

  void Read(ReadCallback reply) override {
    const StartupDocument document = Current();
    if (!IsFeedFirstDocument(document, AllowDevOrigin())) {
      std::move(reply).Run(std::string());
      return;
    }
    std::move(reply).Run(
        GetStartupSession().ContextJson(document, AllowDevOrigin(), base::Time::Now()));
  }

  void AllowsSaved(const std::string& authority,
                   const std::string& revision,
                   AllowsSavedCallback reply) override {
    std::move(reply).Run(GetStartupSession().AllowsSaved(
        Current(), AllowDevOrigin(), authority, revision, base::Time::Now()));
  }

  void ClaimLaunch(ClaimLaunchCallback reply) override {
    std::move(reply).Run(
        GetStartupSession().ClaimLaunch(Current(), AllowDevOrigin()));
  }

  void SignOut(SignOutCallback reply) override {
    GetStartupSession().SignOut(Current(), AllowDevOrigin());
    std::move(reply).Run();
  }

  void RetireCredential(const std::string& expected_bearer,
                        RetireCredentialCallback reply) override {
    std::move(reply).Run(GetStartupSession().RetireCredential(
        Current(), AllowDevOrigin(), expected_bearer));
  }

  void Retry(const std::string& generation, RetryCallback reply) override {
    // Accept or reject from memory. S1 owns the supervisor attempt. A stale
    // generation, origin, subframe or off-the-record document is rejected.
    std::move(reply).Run(
        GetStartupSession().Retry(Current(), AllowDevOrigin(), generation));
  }

  const uintptr_t profile_key_;
  uint64_t listener_ = 0;
  mojo::Remote<chrome::mojom::MagicanFeedFirstClient> client_;
  base::WeakPtrFactory<FeedFirstDocument> weak_factory_{this};
};

}  // namespace

void BindFeedFirst(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver) {
  if (!frame) {
    return;
  }
  auto* profile = Profile::FromBrowserContext(frame->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return;
  }
  GetStartupSession().Touch(reinterpret_cast<uintptr_t>(profile),
                            ProfileStableId(*profile));
  if (!IsStartupSurface(Describe(*frame), AllowDevOrigin())) {
    return;
  }
  base::MakeSelfDeleting<FeedFirstDocument>(*frame, std::move(receiver));
}

}  // namespace magican::startup
