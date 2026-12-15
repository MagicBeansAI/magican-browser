// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_TAB_OFFERS_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_TAB_OFFERS_H_

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "content/public/browser/weak_document_ptr.h"
#include "url/gurl.h"

class Profile;

namespace content {
class WebContents;
}

namespace magican::welcome {

// Opaque offers for the profile's open browser tabs that allow AI context,
// for the Welcome First Drop. An id names one tab document at one URL and
// carries no authority by itself. It stays the same while that document is
// unchanged and lapses when the tab navigates or closes.
class WelcomeTabOffers {
 public:
  struct SelectedNote {
    content::WeakDocumentPtr document;
    std::string text;
  };
  using SelectedNoteCallback =
      base::OnceCallback<void(base::expected<SelectedNote, std::string>)>;

  struct Offers {
    Offers();
    Offers(Offers&&);
    Offers& operator=(Offers&&);
    ~Offers();

    // The front tab of the most recently active window, if it is offered.
    std::string selected;
    // `{offer_id, title, site}` entries, at most first_drop::kMaxTabOffers.
    base::ListValue tabs;
  };

  WelcomeTabOffers();
  WelcomeTabOffers(const WelcomeTabOffers&) = delete;
  WelcomeTabOffers& operator=(const WelcomeTabOffers&) = delete;
  ~WelcomeTabOffers();

  // Re-reads the tabs of `profile`'s normal windows, front window first.
  // Ids from an earlier read that no longer name a live tab are dropped.
  Offers Refresh(Profile& profile);

  // Resolves ids from the latest Refresh to `{url, title}` for the exact tab
  // documents they were issued for. Returns "page_changed" when a tab
  // navigated or closed, or "page_denied" when it no longer allows AI context.
  base::expected<base::ListValue, std::string> Bind(
      Profile& profile,
      const std::vector<std::string>& ids) const;

  // Reads only the current user selection from one exact live offer.
  void ReadSelectedNote(Profile& profile,
                        std::string_view id,
                        SelectedNoteCallback callback) const;

  void Reset();

  // A committed, settled http(s) page whose tab allows AI context.
  static bool CanOffer(content::WebContents& contents);

 private:
  struct Offer {
    Offer(content::WeakDocumentPtr document, GURL url);
    Offer(const Offer&);
    Offer& operator=(const Offer&);
    ~Offer();

    content::WeakDocumentPtr document;
    GURL url;
  };
  std::map<std::string, Offer> offers_;
};

}  // namespace magican::welcome

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_TAB_OFFERS_H_
