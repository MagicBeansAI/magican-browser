// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/server_settings_document.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/drop_lite/drop_lite_document.h"
#include "chrome/browser/magican/settings_ui/settings_ui_service.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#endif
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_settings.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "url/origin.h"

namespace magican::settings_ui {
namespace {

constexpr char kUnavailable[] =
    R"({"ok":false,"error":"Magican Settings is unavailable"})";
constexpr char kBadArguments[] =
    R"({"ok":false,"error":"Invalid Magican Settings arguments"})";

class AdmittedSettingsDocument final
    : public content::DocumentUserData<AdmittedSettingsDocument> {
 public:
  SettingsSurface surface() const { return surface_; }
#if BUILDFLAG(IS_MAC)
  const auto& workspace_key() const { return workspace_key_; }
#endif

 private:
  friend class content::DocumentUserData<AdmittedSettingsDocument>;
  AdmittedSettingsDocument(content::RenderFrameHost* frame,
                           SettingsSurface surface)
      : DocumentUserData(frame),
        surface_(surface)
#if BUILDFLAG(IS_MAC)
        ,
        workspace_key_(WorkspaceDocumentKey(*frame))
#endif
  {
  }

  const SettingsSurface surface_;
#if BUILDFLAG(IS_MAC)
  const std::optional<base::UnguessableToken> workspace_key_;
#endif
  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(AdmittedSettingsDocument);

std::optional<SettingsSurface> GetDocumentSurface(
    content::RenderFrameHost& frame) {
#if BUILDFLAG(IS_MAC)
  const auto& url = frame.GetLastCommittedURL();
  if (chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/workspace-menu") {
    return startup::GetWorkspaceMenu(frame)
               ? std::make_optional(SettingsSurface::kWorkspaceMenu)
               : std::nullopt;
  }
  return GetSettingsSurface(frame);
#else
  // Packaged Home can follow login or setup in the same document. Only
  // the drop-only object is admitted here. Its commands still recheck
  // the current Home/Feed path. A dev page must commit Home or Feed.
  if (drop_lite::DropLiteDocument::IsCandidate(frame) ||
      (chrome::IsPackagedMagicanUiUrl(frame.GetLastCommittedURL()) &&
       drop_lite::DropLiteDocument::IsTrustedDocument(frame))) {
    return SettingsSurface::kDropLite;
  }
  return std::nullopt;
#endif
}

bool CanUseServerSettings(content::RenderFrameHost& frame) {
  const auto surface = GetDocumentSurface(frame);
  const auto* document =
      AdmittedSettingsDocument::GetForCurrentDocument(&frame);
  if (!surface || !document || document->surface() != *surface) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (*surface == SettingsSurface::kWorkspace) {
    return document->workspace_key() == WorkspaceDocumentKey(frame);
  }
#endif
  return true;
}

class SettingsNavigationObserver final
    : public content::WebContentsObserver,
      public content::WebContentsUserData<SettingsNavigationObserver> {
 private:
  friend class content::WebContentsUserData<SettingsNavigationObserver>;
  explicit SettingsNavigationObserver(content::WebContents* contents)
      : WebContentsObserver(contents), WebContentsUserData(*contents) {}

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    // A same-document path change cannot convert a normal web page into a
    // privileged Settings document.
    if (!navigation->HasCommitted() || navigation->IsErrorPage() ||
        !navigation->IsInPrimaryMainFrame() || navigation->IsSameDocument()) {
      return;
    }
    auto* frame = navigation->GetRenderFrameHost();
    const auto surface = frame ? GetDocumentSurface(*frame) : std::nullopt;
    if (surface && *surface != SettingsSurface::kThisMac &&
        !AdmittedSettingsDocument::GetForCurrentDocument(frame)) {
      AdmittedSettingsDocument::CreateForCurrentDocument(frame, *surface);
    }
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(SettingsNavigationObserver);

class ServerSettingsDocument final
    : public content::DocumentService<chrome::mojom::MagicanSettings> {
 public:
  ServerSettingsDocument(
      content::RenderFrameHost& frame,
      mojo::PendingReceiver<chrome::mojom::MagicanSettings> receiver,
      base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key) {}

 private:
  ~ServerSettingsDocument() override {
    weak_factory_.InvalidateWeakPtrs();
    if (drop_document_) {
      drop_document_->Disconnect();
    }
  }

  void Probe(ProbeCallback reply) override {
    if (!CanUseServerSettings(render_frame_host())) {
      std::move(reply).Run(false);
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (GetDocumentSurface(render_frame_host()) ==
        SettingsSurface::kWorkspaceMenu) {
      FinishProbe(std::move(reply), true);
      return;
    }
    CheckServerSettingsOrigin(
        render_frame_host(),
        base::BindOnce(&ServerSettingsDocument::FinishProbe,
                       weak_factory_.GetWeakPtr(), std::move(reply)));
#else
    FinishProbe(std::move(reply), true);
#endif
  }

  void FinishProbe(ProbeCallback reply, bool allowed) {
    const bool current = allowed && CanUseServerSettings(render_frame_host());
    admitted_ |= current;
    std::move(reply).Run(current);
  }

  void Invoke(const std::string& command,
              const std::string& arguments_json,
              InvokeCallback reply) override {
    if (!admitted_ || !CanUseServerSettings(render_frame_host())) {
      std::move(reply).Run(kUnavailable);
      return;
    }
    if (command.size() > 64 ||
        arguments_json.size() > credential::kMaxRequestFrameBytes) {
      std::move(reply).Run(kBadArguments);
      return;
    }
    auto args =
        base::JSONReader::ReadDict(arguments_json, base::JSON_PARSE_RFC);
    if (!args) {
      std::move(reply).Run(kBadArguments);
      return;
    }
    auto finish = base::BindOnce(&ServerSettingsDocument::Reply,
                                 weak_factory_.GetWeakPtr(), std::move(reply));
    if (GetDocumentSurface(render_frame_host()) == SettingsSurface::kDropLite) {
      if (!drop_lite::DropLiteDocument::IsCandidate(render_frame_host())) {
        std::move(finish).Run(
            base::DictValue()
                .Set("ok", false)
                .Set("error", "Lite is unavailable for this action"));
        return;
      }
      auto* drop = drop_lite::DropLiteDocument::GetOrCreateForCurrentDocument(
          &render_frame_host());
      drop_document_ = drop->GetWeakPtr();
      drop->Invoke(command, *args, std::move(finish));
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (const auto* menu = startup::GetWorkspaceMenu(render_frame_host())) {
      // Dispatch can close the bubble and destroy the registered callback.
      auto invoke = *menu;
      invoke.Run(render_frame_host(), command, std::move(*args),
                 std::move(finish));
      return;
    }
    RunSettingsUiCommand(render_frame_host(), command, std::move(*args),
                         std::move(finish));
#else
    std::move(finish).Run(
        base::DictValue().Set("ok", false).Set("error", "Lite is unavailable"));
#endif
  }

  void Reply(InvokeCallback reply, base::DictValue result) {
    if (!CanUseServerSettings(render_frame_host())) {
      std::move(reply).Run(kUnavailable);
      return;
    }
    std::move(reply).Run(base::WriteJson(result).value_or(kUnavailable));
  }

  bool admitted_ = false;
  base::WeakPtr<drop_lite::DropLiteDocument> drop_document_;
  base::WeakPtrFactory<ServerSettingsDocument> weak_factory_{this};
};

}  // namespace

void ObserveSettingsNavigation(content::WebContents* contents) {
  auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()) {
    SettingsNavigationObserver::CreateForWebContents(contents);
  }
}

void BindServerSettings(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanSettings> receiver) {
  if (frame && CanUseServerSettings(*frame)) {
    base::MakeSelfDeleting<ServerSettingsDocument>(*frame, std::move(receiver));
  }
}

}  // namespace magican::settings_ui
