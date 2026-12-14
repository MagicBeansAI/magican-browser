// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_PROFILE_WRITER_H_
#define CHROME_BROWSER_IMPORTER_PROFILE_WRITER_H_

#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "build/build_config.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/history/core/browser/history_types.h"
#include "components/search_engines/template_url_service.h"
#include "url/gurl.h"

class Profile;

namespace autofill {
class AutocompleteEntry;
}

namespace password_manager {
struct PasswordForm;
}  // namespace password_manager

namespace importer {
struct ChromiumImportRunSummary;
}  // namespace importer

namespace user_data_importer {
struct ImportedBookmarkEntry;
}  // namespace user_data_importer

// ProfileWriter encapsulates profile for writing entries into it.
// This object must be invoked on UI thread.
class ProfileWriter : public base::RefCountedThreadSafe<ProfileWriter> {
 public:
  explicit ProfileWriter(Profile* profile);

  ProfileWriter(const ProfileWriter&) = delete;
  ProfileWriter& operator=(const ProfileWriter&) = delete;

  // These functions return true if the corresponding model has been loaded.
  // If the models haven't been loaded, the importer waits to run until they've
  // completed.
  virtual bool BookmarkModelIsLoaded() const;
  virtual bool TemplateURLServiceIsLoaded() const;

  void CommitImportedBookmarks(base::OnceCallback<void(bool)> done);

  // Helper methods for adding data to local stores.
  virtual void AddPasswordForm(const password_manager::PasswordForm& form);

  virtual void AddHistoryPage(const history::URLRows& page,
                              history::VisitSource visit_source);

  // Like AddHistoryPage(), and reports what the history backend stored once
  // it is committed. `callback` is dropped if history shuts down first.
  virtual void AddImportedHistoryPages(
      const history::URLRows& pages,
      history::VisitSource visit_source,
      base::OnceCallback<void(const history::AddPagesResult&)> callback);

  virtual void AddHomepage(const GURL& homepage);

  // Chromium-family imports: the source used `homepage` as its home page
  // (not the New Tab page), so the target does too. Each pref is left alone
  // when policy manages it.
  virtual void AddHomepageAndUseIt(const GURL& homepage);

  // Adds the |bookmarks| to the bookmark model.
  //
  // (a) If the bookmarks bar is empty:
  //     (i) If |bookmarks| includes at least one bookmark that was originally
  //         located in a toolbar, all such bookmarks are imported directly to
  //         the toolbar; any other bookmarks are imported to a subfolder in
  //         the toolbar.
  //     (i) If |bookmarks| includes no bookmarks that were originally located
  //         in a toolbar, all bookmarks are imported directly to the toolbar.
  // (b) If the bookmarks bar is not empty, all bookmarks are imported to a
  //     subfolder in the toolbar.
  //
  // In either case, if a subfolder is created, the name will be the value of
  // |top_level_folder_name|, unless a folder with this name already exists.
  // If a folder with this name already exists, then the name is uniquified.
  // For example, if |first_folder_name| is 'Imported from IE' and a folder with
  // the name 'Imported from IE' already exists in the bookmarks toolbar, then
  // we will instead create a subfolder named 'Imported from IE (1)'.
  virtual void AddBookmarks(
      const std::vector<user_data_importer::ImportedBookmarkEntry>& bookmarks,
      const std::u16string& top_level_folder_name);

  // Bookmark meta info keys for Chromium-family imports (Magican).
  //
  // On the import root folder: the source key (browser id + profile dir).
  static constexpr char kImportSourceMetaInfoKey[] = "magican_import_source";
  // On each imported node: the node's GUID in the source browser.
  static constexpr char kImportGuidMetaInfoKey[] = "magican_import_guid";

  // Adds Chromium-family `bookmarks` under the import root folder of
  // `source_key`, so importing the same profile again adds nothing twice:
  //
  // - The root is found by its kImportSourceMetaInfoKey meta info, not by its
  //   title, so renaming or moving it is harmless. It is created at the end of
  //   the bookmark bar, named `root_folder_name`, when there is none.
  // - Inside the root, folders merge by (parent, title).
  // - A URL is skipped when a node under the root already carries its source
  //   GUID, or when the same URL already sits in its target folder. An empty
  //   folder is skipped when its target folder already has one by that name.
  //
  // Bookmarks the user deleted come back only if the importer sends them
  // again; it sends only entries newer than the ledger watermark.
  // A complete workspace copy reuses only an exact bookmark at its source
  // path. A changed title, URL or path is copied alongside the previous one.
  // Returns the number of nodes added.
  virtual size_t AddBookmarksUnderImportRoot(
      const std::vector<user_data_importer::ImportedBookmarkEntry>& bookmarks,
      const std::u16string& root_folder_name,
      const std::string& source_key,
      bool require_complete_copy = false);

  // Folds a finished Chromium-family import into the target profile's import
  // ledger (chromium_import_ledger.h). Holds no URLs.
  virtual void RecordChromiumImport(
      const std::string& source_key,
      const importer::ChromiumImportRunSummary& run);

  virtual void AddFavicons(const favicon_base::FaviconUsageDataList& favicons);

  // Adds the TemplateURLs in |template_urls| to the local store.
  // Some TemplateURLs in |template_urls| may conflict (same keyword or same
  // host name in the URL) with existing TemplateURLs in the local store, in
  // which case the existing ones take precedence and the duplicates in
  // |template_urls| are deleted. If |unique_on_host_and_path| is true, a
  // TemplateURL is only added if there is not an existing TemplateURL that has
  // a replaceable search url with the same host+path combination.
  virtual void AddKeywords(
      TemplateURLService::OwnedTemplateURLVector template_urls,
      bool unique_on_host_and_path);

  // Adds the imported autocomplete entries that don't exist yet to the
  // autofill database; existing entries keep their local usage data.
  virtual void AddAutocompleteFormDataEntries(
      const std::vector<autofill::AutocompleteEntry>& autocomplete_entries);

 protected:
  friend class base::RefCountedThreadSafe<ProfileWriter>;

  virtual ~ProfileWriter();

 private:
  const raw_ptr<Profile> profile_;
};

#endif  // CHROME_BROWSER_IMPORTER_PROFILE_WRITER_H_
