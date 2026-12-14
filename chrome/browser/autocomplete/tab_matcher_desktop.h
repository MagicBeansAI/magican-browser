// Copyright 2021 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_AUTOCOMPLETE_TAB_MATCHER_DESKTOP_H_
#define CHROME_BROWSER_AUTOCOMPLETE_TAB_MATCHER_DESKTOP_H_

#include <utility>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "chrome/browser/profiles/profile.h"
#include "components/omnibox/browser/tab_matcher.h"
#include "components/search_engines/template_url_service.h"
#include "content/public/browser/web_contents.h"

// Implementation of TabMatcher shared across all desktop platforms.
class TabMatcherDesktop : public TabMatcher {
 public:
  using WebContentsGetter = base::RepeatingCallback<content::WebContents*()>;

  TabMatcherDesktop(const TemplateURLService* template_url_service,
                    Profile* profile,
                    WebContentsGetter web_contents_getter = {})
      : template_url_service_(template_url_service),
        profile_(profile),
        web_contents_getter_(std::move(web_contents_getter)) {}

  // TabMatcher implementation.
  bool IsTabOpenWithURL(const GURL& gurl,
                        const AutocompleteInput* input) const override;
  std::vector<TabMatcher::TabWrapper> GetOpenTabs(
      const AutocompleteInput* input,
      bool exclude_active_tab = true) const override;

 private:
  std::vector<content::WebContents*> GetOpenWebContents(
      bool exclude_active_tab = true) const;

  bool IsStrippedURLEqualToWebContentsURL(
      const GURL& stripped_url,
      content::WebContents* web_contents) const;

  raw_ptr<const TemplateURLService> template_url_service_;
  raw_ptr<Profile> profile_ = nullptr;
  WebContentsGetter web_contents_getter_;
};

#endif  // CHROME_BROWSER_AUTOCOMPLETE_TAB_MATCHER_DESKTOP_H_
