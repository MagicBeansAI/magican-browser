// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_tab_offers.h"

#include <utility>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/welcome/welcome_first_drop.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/origin.h"

namespace magican::welcome {
namespace {

constexpr size_t kMaxTitleBytes = 300;

std::string TitleFor(content::WebContents& contents, const GURL& url) {
  const std::string title = base::UTF16ToUTF8(contents.GetTitle());
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(title, base::TRIM_ALL);
  return trimmed.empty()
             ? std::string(url.host())
             : std::string(base::TruncateUTF8ToByteSize(trimmed, kMaxTitleBytes));
}

}  // namespace

WelcomeTabOffers::Offers::Offers() = default;
WelcomeTabOffers::Offers::Offers(Offers&&) = default;
WelcomeTabOffers::Offers& WelcomeTabOffers::Offers::operator=(Offers&&) =
    default;
WelcomeTabOffers::Offers::~Offers() = default;

WelcomeTabOffers::Offer::Offer(content::WeakDocumentPtr offered_document,
                               GURL offered_url)
    : document(std::move(offered_document)), url(std::move(offered_url)) {}
WelcomeTabOffers::Offer::Offer(const Offer&) = default;
WelcomeTabOffers::Offer& WelcomeTabOffers::Offer::operator=(const Offer&) =
    default;
WelcomeTabOffers::Offer::~Offer() = default;

WelcomeTabOffers::WelcomeTabOffers() = default;
WelcomeTabOffers::~WelcomeTabOffers() = default;

// static
bool WelcomeTabOffers::CanOffer(content::WebContents& contents) {
  auto* frame = contents.GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      NoAiTab(&contents)) {
    return false;
  }
  const GURL& url = frame->GetLastCommittedURL();
  return url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
         !url.has_password() && contents.GetVisibleURL() == url &&
         !contents.GetController().GetPendingEntry() &&
         !url::Origin::Create(chrome::GetMagicanUiOrigin())
              .IsSameOriginWith(url);
}

WelcomeTabOffers::Offers WelcomeTabOffers::Refresh(Profile& profile) {
  Offers result;
  std::map<std::string, Offer> current;
  auto add = [&](content::WebContents* contents) -> std::string {
    if (!contents || !CanOffer(*contents)) {
      return {};
    }
    auto* frame = contents->GetPrimaryMainFrame();
    const GURL& url = frame->GetLastCommittedURL();
    for (const auto& [id, offer] : current) {
      if (offer.document.AsRenderFrameHostIfValid() == frame) {
        return id;
      }
    }
    if (current.size() >= first_drop::kMaxTabOffers) {
      return {};
    }
    std::string id;
    for (const auto& [previous_id, offer] : offers_) {
      if (offer.document.AsRenderFrameHostIfValid() == frame &&
          offer.url == url) {
        id = previous_id;
        break;
      }
    }
    if (id.empty()) {
      id = base::UnguessableToken::Create().ToString();
    }
    current.emplace(id, Offer(frame->GetWeakDocumentPtr(), url));
    result.tabs.Append(base::DictValue()
                           .Set("offer_id", id)
                           .Set("title", TitleFor(*contents, url))
                           .Set("site", url.host()));
    return id;
  };

  bool front = true;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&](BrowserWindowInterface* window) {
        if (window->IsDeleteScheduled() ||
            window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
            window->GetProfile() != &profile) {
          return true;
        }
        TabStripModel* tabs = window->GetTabStripModel();
        if (!tabs) {
          return true;
        }
        if (std::exchange(front, false)) {
          result.selected = add(tabs->GetActiveWebContents());
        }
        for (int index = 0; index < tabs->count(); ++index) {
          add(tabs->GetWebContentsAt(index));
        }
        return current.size() < first_drop::kMaxTabOffers;
      });
  offers_ = std::move(current);
  return result;
}

base::expected<base::ListValue, std::string> WelcomeTabOffers::Bind(
    Profile& profile,
    const std::vector<std::string>& ids) const {
  base::ListValue pages;
  for (const auto& id : ids) {
    const auto found = offers_.find(id);
    auto* frame = found != offers_.end()
                      ? found->second.document.AsRenderFrameHostIfValid()
                      : nullptr;
    auto* contents =
        frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
    if (!contents || contents->GetPrimaryMainFrame() != frame ||
        contents->GetBrowserContext() != &profile ||
        frame->GetLastCommittedURL() != found->second.url) {
      return base::unexpected(std::string("page_changed"));
    }
    if (!CanOffer(*contents)) {
      return base::unexpected(std::string("page_denied"));
    }
    pages.Append(base::DictValue()
                     .Set("url", found->second.url.spec())
                     .Set("title", TitleFor(*contents, found->second.url)));
  }
  return pages;
}

void WelcomeTabOffers::Reset() {
  offers_.clear();
}

}  // namespace magican::welcome
