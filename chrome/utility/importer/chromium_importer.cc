// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_importer.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/cstring_view.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/common/importer/importer_autofill_form_data_entry.h"
#include "chrome/common/importer/importer_bridge.h"
#include "chrome/common/importer/profile_import.mojom.h"
#include "chrome/utility/importer/chromium_file_snapshot.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/strings/grit/components_strings.h"
#include "components/user_data_importer/common/importer_url_row.h"
#include "components/user_data_importer/content/favicon_reencode.h"
#include "sql/database.h"
#include "sql/statement.h"
#include "url/gurl.h"

namespace {

using user_data_importer::ImportedBookmarkEntry;

// Caps. Real profiles sit far below them; anything above is either not a
// real profile or not worth stalling the import for.
constexpr size_t kMaxBookmarksFileBytes = 64 * 1024 * 1024;
constexpr size_t kMaxBookmarks = 200'000;
constexpr int64_t kMaxFaviconsDbBytes = 512LL * 1024 * 1024;
constexpr size_t kMaxFavicons = 10'000;
constexpr int64_t kMaxHistoryDbBytes = 2LL * 1024 * 1024 * 1024;
// Newest first. The history backend keeps only the last ~90 days anyway.
constexpr int kMaxHistoryRows = 500'000;
constexpr int64_t kMaxWebDataBytes = 1LL * 1024 * 1024 * 1024;
constexpr int kMaxSearchEngines = 1'000;
constexpr int kMaxAutofillEntries = 100'000;
constexpr size_t kMaxPreferencesBytes = 32 * 1024 * 1024;
constexpr int64_t kMaxLoginDbBytes = 512LL * 1024 * 1024;
// Across both login databases.
constexpr size_t kMaxLogins = 100'000;

// Chromium's favicon_base::IconType::kFavicon as stored in `favicons`.
constexpr int kFaviconIconType = 1;

// Chromium stores times as microseconds since 1601-01-01 UTC ("WebKit"
// time), as integers in SQLite and as decimal strings in JSON.
base::Time WebKitMicrosToTime(int64_t micros) {
  if (micros <= 0) {
    return base::Time();
  }
  return base::Time::FromDeltaSinceWindowsEpoch(base::Microseconds(micros));
}

// Null maps to 0, which every stored time is above.
int64_t TimeToWebKitMicros(base::Time time) {
  return time.is_null() ? 0 : time.ToDeltaSinceWindowsEpoch().InMicroseconds();
}

base::Time ParseWebKitTimeString(const std::string* value) {
  int64_t micros = 0;
  if (!value || !base::StringToInt64(*value, &micros)) {
    return base::Time();
  }
  return WebKitMicrosToTime(micros);
}

// A node without a usable `date_added` counts as created now, as Chromium
// does when it adds a bookmark without a time.
base::Time ParseCreationTime(const base::DictValue& node) {
  base::Time time = ParseWebKitTimeString(node.FindString("date_added"));
  return time.is_null() ? base::Time::Now() : time;
}

std::string ParseGuid(const std::string* value) {
  if (!value) {
    return std::string();
  }
  base::Uuid uuid = base::Uuid::ParseCaseInsensitive(*value);
  return uuid.is_valid() ? uuid.AsLowercaseString() : std::string();
}

// Walks one Bookmarks JSON root into ImportedBookmarkEntry rows. Non-empty
// folders are implied by their children's paths; empty folders are emitted
// as folder entries so they survive the import.
class BookmarkWalker {
 public:
  BookmarkWalker(std::vector<ImportedBookmarkEntry>* out, bool strict)
      : out_(out), strict_(strict) {}

  bool complete() const { return complete_; }
  bool capped() const { return capped_; }

  // JSONReader limits nesting depth, which bounds this recursion.
  void Walk(const base::DictValue& folder,
            const std::vector<std::u16string>& path,
            bool in_toolbar) {
    const base::ListValue* children = folder.FindList("children");
    if (!children) {
      complete_ = false;
      return;
    }
    for (const base::Value& child_value : *children) {
      if (out_->size() >= kMaxBookmarks) {
        capped_ = true;
        return;
      }
      const base::DictValue* child = child_value.GetIfDict();
      if (!child) {
        complete_ = false;
        continue;
      }
      const std::string* type = child->FindString("type");
      const std::string* name = child->FindString("name");
      std::u16string title = name ? base::UTF8ToUTF16(*name) : std::u16string();
      if (type && *type == "url") {
        const std::string* url = child->FindString("url");
        if (!url) {
          complete_ = false;
          continue;
        }
        GURL gurl(*url);
        if (!gurl.is_valid()) {
          complete_ = false;
          continue;
        }
        ImportedBookmarkEntry entry;
        entry.in_toolbar = in_toolbar;
        entry.is_folder = false;
        entry.url = std::move(gurl);
        entry.path = path;
        entry.title = std::move(title);
        entry.creation_time = ParseCreationTime(*child);
        entry.source_guid = ParseGuid(child->FindString("guid"));
        out_->push_back(std::move(entry));
      } else if (type && *type == "folder") {
        const base::ListValue* grandchildren = child->FindList("children");
        if (strict_ && !grandchildren) {
          complete_ = false;
          continue;
        }
        if (grandchildren && !grandchildren->empty()) {
          std::vector<std::u16string> child_path = path;
          child_path.push_back(std::move(title));
          Walk(*child, child_path, in_toolbar);
          continue;
        }
        ImportedBookmarkEntry entry;
        entry.in_toolbar = in_toolbar;
        entry.is_folder = true;
        entry.path = path;
        entry.title = std::move(title);
        entry.creation_time = ParseCreationTime(*child);
        entry.source_guid = ParseGuid(child->FindString("guid"));
        out_->push_back(std::move(entry));
      } else {
        complete_ = false;
      }
    }
  }

 private:
  const raw_ptr<std::vector<ImportedBookmarkEntry>> out_;
  const bool strict_;
  bool complete_ = true;
  bool capped_ = false;
};

}  // namespace

ChromiumImporter::ChromiumImporter() = default;

ChromiumImporter::~ChromiumImporter() = default;

void ChromiumImporter::SetVerifiedWorkspaceBookmarks(
    chrome::mojom::VerifiedWorkspaceBookmarksPtr verified_bookmarks) {
  verified_bookmarks_ = std::move(verified_bookmarks);
}

void ChromiumImporter::StartImport(
    const user_data_importer::SourceProfile& source_profile,
    uint16_t items,
    ImporterBridge* bridge) {
  bridge_ = bridge;
  source_profile_ = source_profile;
  items_ = items;

  bridge_->NotifyStarted();

  // Copies go into the browser-owned directory; without one, nothing is read.
  snapshot_ =
      std::make_unique<ChromiumFileSnapshot>(source_profile.source_path);
  if ((source_profile.require_complete_copy &&
       !base::DirectoryExists(source_profile.source_path)) ||
      !snapshot_->Init(source_profile.snapshot_dir)) {
    snapshot_.reset();
  }

  RunItem(user_data_importer::HOME_PAGE, &ChromiumImporter::ImportHomePage);
  // History before bookmarks: favicons are kept only for URLs already in
  // history or bookmarks.
  RunItem(user_data_importer::HISTORY, &ChromiumImporter::ImportHistory);
  RunItem(user_data_importer::FAVORITES, &ChromiumImporter::ImportBookmarks);
  verified_bookmarks_.reset();
  RunItem(user_data_importer::SEARCH_ENGINES,
          &ChromiumImporter::ImportSearchEngines);
  RunItem(user_data_importer::AUTOFILL_FORM_DATA,
          &ChromiumImporter::ImportAutofillFormData);
  RunItem(user_data_importer::PASSWORDS, &ChromiumImporter::ImportPasswords);

  // Delete the copies before reporting the end of the import.
  web_data_.reset();
  snapshot_.reset();
  bridge_->NotifyEnded();
}

void ChromiumImporter::RunItem(user_data_importer::ImportItem item,
                               void (ChromiumImporter::*import)()) {
  if (!(items_ & item) || cancelled()) {
    return;
  }
  bridge_->NotifyItemStarted(item);
  if (snapshot_) {
    (this->*import)();
  } else {
    // No private directory to copy into: nothing can be read safely.
    bridge_->NotifyItemFailed(item,
                              importer::ImportItemError::kSourceUnreadable);
  }
  bridge_->NotifyItemEnded(item);
}

void ChromiumImporter::ReportSnapshotError(user_data_importer::ImportItem item,
                                           ChromiumFileSnapshot::Error error) {
  switch (error) {
    case ChromiumFileSnapshot::Error::kMissing:
      return;
    case ChromiumFileSnapshot::Error::kTooLarge:
      bridge_->NotifyItemFailed(item,
                                importer::ImportItemError::kSourceTooLarge);
      return;
    case ChromiumFileSnapshot::Error::kUnreadable:
      bridge_->NotifyItemFailed(item,
                                importer::ImportItemError::kSourceUnreadable);
      return;
  }
}

std::u16string ChromiumImporter::GetImportFolderName() const {
  const std::u16string& browser = source_profile_.importer_name;
  const std::u16string& profile = source_profile_.profile;
  if (profile.empty() || profile == browser) {
    return browser;
  }
  return browser + u" \u00b7 " + profile;
}

base::expected<sql::Database*, ChromiumFileSnapshot::Error>
ChromiumImporter::GetWebData() {
  if (!web_data_) {
    web_data_ = snapshot_->OpenSqliteCopy("Web Data", kMaxWebDataBytes);
  }
  if (!web_data_->has_value()) {
    return base::unexpected(web_data_->error());
  }
  return web_data_->value().get();
}

void ChromiumImporter::ImportHomePage() {
  base::expected<std::string, ChromiumFileSnapshot::Error> contents =
      snapshot_->ReadSmallFile("Preferences", kMaxPreferencesBytes);
  if (!contents.has_value()) {
    ReportSnapshotError(user_data_importer::HOME_PAGE, contents.error());
    return;
  }
  std::optional<base::DictValue> prefs =
      base::JSONReader::ReadDict(*contents, base::JSON_PARSE_RFC);
  if (!prefs) {
    bridge_->NotifyItemFailed(user_data_importer::HOME_PAGE,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }
  // Chromium's default is the New Tab page, which needs no import.
  if (prefs->FindBool("homepage_is_newtabpage").value_or(true)) {
    return;
  }
  const std::string* homepage = prefs->FindString("homepage");
  if (!homepage) {
    return;
  }
  GURL url(*homepage);
  if (url.is_valid() && url.SchemeIsHTTPOrHTTPS()) {
    bridge_->AddHomePage(url);
  }
}

void ChromiumImporter::ImportHistory() {
  base::expected<std::unique_ptr<sql::Database>, ChromiumFileSnapshot::Error>
      db = snapshot_->OpenSqliteCopy("History", kMaxHistoryDbBytes);
  if (!db.has_value()) {
    if (source_profile_.require_complete_copy &&
        db.error() == ChromiumFileSnapshot::Error::kMissing) {
      for (std::string_view companion : {"History-wal", "History-journal"}) {
        const auto file = snapshot_->ReadSmallFile(companion, /*max_bytes=*/0);
        if (file.has_value() ||
            file.error() != ChromiumFileSnapshot::Error::kMissing) {
          bridge_->NotifyItemFailed(
              user_data_importer::HISTORY,
              importer::ImportItemError::kSourceUnreadable);
          return;
        }
      }
    }
    ReportSnapshotError(user_data_importer::HISTORY, db.error());
    return;
  }
  const bool strict = source_profile_.require_complete_copy;
  // An ordinary import brings in the latest visit per URL. A workspace
  // copy keeps each visible source visit the destination history accepts.
  constexpr base::cstring_view kVisitsQuery =
      "SELECT u.url, u.title, 1, (v.transition & 255) = 1, v.visit_time "
      "FROM visits v JOIN urls u ON u.id = v.url "
      "WHERE u.hidden = 0 AND v.visit_time > ? "
      "ORDER BY v.visit_time DESC LIMIT ?";
  constexpr base::cstring_view kUrlsQuery =
      "SELECT url, title, visit_count, typed_count, last_visit_time "
      "FROM urls WHERE hidden = 0 AND last_visit_time > ? "
      "ORDER BY last_visit_time DESC LIMIT ?";
  sql::Statement s(
      (*db)->GetUniqueStatement(strict ? kVisitsQuery : kUrlsQuery));
  if (!s.is_valid()) {
    bridge_->NotifyItemFailed(user_data_importer::HISTORY,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }
  // Re-imports read only what was visited since the last import (the ledger
  // watermark); the backend also skips visits it already has.
  s.BindInt64(0, TimeToWebKitMicros(source_profile_.history_watermark));
  s.BindInt(1, kMaxHistoryRows + (strict ? 1 : 0));

  int seen = 0;
  std::vector<user_data_importer::ImporterURLRow> rows;
  while (!cancelled() && s.Step()) {
    if (strict && ++seen > kMaxHistoryRows) {
      bridge_->NotifyItemFailed(user_data_importer::HISTORY,
                                importer::ImportItemError::kSourceTooLarge);
      return;
    }
    GURL url(s.ColumnStringView(0));
    const base::Time last_visit = WebKitMicrosToTime(s.ColumnInt64(4));
    if (!url.is_valid() || last_visit.is_null()) {
      if (strict) {
        bridge_->NotifyItemFailed(user_data_importer::HISTORY,
                                  importer::ImportItemError::kSourceMalformed);
        return;
      }
      continue;
    }
    if (!strict && !url.SchemeIsHTTPOrHTTPS()) {
      continue;
    }
    user_data_importer::ImporterURLRow row(url);
    row.title = s.ColumnString16(1);
    row.visit_count = std::max(1, s.ColumnInt(2));
    // Typed counts keep omnibox ranking close to the source browser's.
    row.typed_count = std::max(0, s.ColumnInt(3));
    row.last_visit = last_visit;
    row.hidden = false;
    rows.push_back(std::move(row));
  }

  if (strict && !cancelled() && !s.Succeeded()) {
    bridge_->NotifyItemFailed(user_data_importer::HISTORY,
                              importer::ImportItemError::kSourceUnreadable);
    return;
  }
  if (!rows.empty() && !cancelled()) {
    bridge_->SetHistoryItems(rows,
                             user_data_importer::VISIT_SOURCE_BROWSER_IMPORTED);
  }
}

void ChromiumImporter::ImportBookmarks() {
  std::vector<ImportedBookmarkEntry> bookmarks;
  const bool local_complete = ReadBookmarksFile("Bookmarks", &bookmarks);
  const bool account_complete =
      ReadBookmarksFile("AccountBookmarks", &bookmarks);
  if (source_profile_.require_complete_copy &&
      (!local_complete || !account_complete)) {
    return;
  }

  // Favicons are offered for every bookmarked page, not just new bookmarks:
  // the browser only fills icons that are missing, so a Favicons file that
  // was busy on an earlier import is made up for now. New bookmarks first.
  std::vector<GURL> favicon_pages;
  std::vector<GURL> older_pages;

  // Re-imports consider only bookmarks added since the last import (the
  // ledger watermark), so bookmarks the user deleted here stay deleted.
  const base::Time watermark = source_profile_.bookmarks_watermark;
  if (!watermark.is_null()) {
    std::erase_if(bookmarks, [&](const ImportedBookmarkEntry& entry) {
      const bool old = entry.creation_time <= watermark;
      if (old && !entry.is_folder) {
        older_pages.push_back(entry.url);
      }
      return old;
    });
  }
  for (const ImportedBookmarkEntry& entry : bookmarks) {
    if (!entry.is_folder) {
      favicon_pages.push_back(entry.url);
    }
  }
  favicon_pages.insert(favicon_pages.end(), older_pages.begin(),
                       older_pages.end());
  if (cancelled()) {
    return;
  }
  if (!bookmarks.empty()) {
    bridge_->AddBookmarks(bookmarks, GetImportFolderName());
  }
  ImportFavicons(favicon_pages);
}

bool ChromiumImporter::ReadBookmarksFile(
    std::string_view name,
    std::vector<ImportedBookmarkEntry>* bookmarks) {
  if (source_profile_.require_complete_copy) {
    if (!verified_bookmarks_) {
      bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                                importer::ImportItemError::kSourceUnreadable);
      return false;
    }
    const auto& bytes = name == "Bookmarks" ? verified_bookmarks_->local
                                            : verified_bookmarks_->account;
    if (bytes.size() > kMaxBookmarksFileBytes) {
      bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                                importer::ImportItemError::kSourceTooLarge);
      return false;
    }
    return bytes.size() == 0 ||
           ParseBookmarks(base::as_string_view(base::span(bytes)), bookmarks);
  }
  const auto contents = snapshot_->ReadSmallFile(name, kMaxBookmarksFileBytes);
  if (!contents.has_value()) {
    ReportSnapshotError(user_data_importer::FAVORITES, contents.error());
    return contents.error() == ChromiumFileSnapshot::Error::kMissing;
  }
  return ParseBookmarks(*contents, bookmarks);
}

bool ChromiumImporter::ParseBookmarks(
    std::string_view contents,
    std::vector<ImportedBookmarkEntry>* bookmarks) {
  std::optional<base::DictValue> file =
      base::JSONReader::ReadDict(contents, base::JSON_PARSE_RFC);
  const base::DictValue* roots = file ? file->FindDict("roots") : nullptr;
  if (!roots) {
    bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                              importer::ImportItemError::kSourceMalformed);
    return false;
  }

  if (source_profile_.require_complete_copy) {
    for (const auto [root_name, value] : *roots) {
      if (!value.is_dict() || (root_name != "bookmark_bar" &&
                               root_name != "other" && root_name != "synced")) {
        bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                                  importer::ImportItemError::kSourceMalformed);
        return false;
      }
    }
  }
  BookmarkWalker walker(bookmarks, source_profile_.require_complete_copy);
  if (const base::DictValue* bar = roots->FindDict("bookmark_bar")) {
    // Like the Safari importer, the bar is a named first path element.
    walker.Walk(*bar,
                {bridge_->GetLocalizedString(IDS_BOOKMARK_BAR_FOLDER_NAME)},
                /*in_toolbar=*/true);
  }
  if (const base::DictValue* other = roots->FindDict("other")) {
    walker.Walk(*other, {}, /*in_toolbar=*/false);
  }
  if (const base::DictValue* synced = roots->FindDict("synced")) {
    const std::string* synced_name = synced->FindString("name");
    std::u16string folder = synced_name && !synced_name->empty()
                                ? base::UTF8ToUTF16(*synced_name)
                                : std::u16string(u"Mobile bookmarks");
    walker.Walk(*synced, {std::move(folder)}, /*in_toolbar=*/false);
  }
  if (source_profile_.require_complete_copy) {
    if (walker.capped()) {
      bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                                importer::ImportItemError::kSourceTooLarge);
      return false;
    }
    if (!walker.complete()) {
      bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                                importer::ImportItemError::kSourceMalformed);
      return false;
    }
  }
  return true;
}

void ChromiumImporter::ImportSearchEngines() {
  base::expected<sql::Database*, ChromiumFileSnapshot::Error> db = GetWebData();
  if (!db.has_value()) {
    ReportSnapshotError(user_data_importer::SEARCH_ENGINES, db.error());
    return;
  }
  // Only engines the user added: prepopulated ones (prepopulate_id != 0)
  // already exist here, starter-pack and policy engines are not the user's,
  // safe_for_autoreplace = 1 marks an engine Chromium discovered on a site by
  // itself (the user never configured it; activating one clears the flag),
  // and is_active = 2 marks an engine the user turned off. Older schemas lack
  // some of these columns.
  std::string query =
      "SELECT short_name, keyword, url FROM keywords WHERE prepopulate_id = 0";
  if ((*db)->DoesColumnExist("keywords", "safe_for_autoreplace")) {
    query += " AND safe_for_autoreplace = 0";
  }
  if ((*db)->DoesColumnExist("keywords", "starter_pack_id")) {
    query += " AND starter_pack_id = 0";
  }
  if ((*db)->DoesColumnExist("keywords", "created_by_policy")) {
    query += " AND created_by_policy = 0";
  }
  if ((*db)->DoesColumnExist("keywords", "is_active")) {
    query += " AND is_active != 2";
  }
  query += " LIMIT ?";
  sql::Statement s((*db)->GetUniqueStatement(query));
  if (!s.is_valid()) {
    bridge_->NotifyItemFailed(user_data_importer::SEARCH_ENGINES,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }
  s.BindInt(0, kMaxSearchEngines);

  std::vector<user_data_importer::SearchEngineInfo> engines;
  while (s.Step() && !cancelled()) {
    user_data_importer::SearchEngineInfo engine;
    engine.display_name = s.ColumnString16(0);
    engine.keyword = s.ColumnString16(1);
    // Chromium stores the template form ("{searchTerms}"), which the browser
    // side accepts as is.
    engine.url = s.ColumnString16(2);
    if (engine.keyword.empty() || engine.url.empty()) {
      continue;
    }
    engines.push_back(std::move(engine));
  }
  if (!engines.empty() && !cancelled()) {
    // Never replaces an engine that already exists (same keyword, or same
    // host and path), and never changes the default search engine.
    bridge_->SetKeywords(engines, /*unique_on_host_and_path=*/true);
  }
}

void ChromiumImporter::ImportAutofillFormData() {
  base::expected<sql::Database*, ChromiumFileSnapshot::Error> db = GetWebData();
  if (!db.has_value()) {
    ReportSnapshotError(user_data_importer::AUTOFILL_FORM_DATA, db.error());
    return;
  }
  sql::Statement s((*db)->GetUniqueStatement(
      "SELECT name, value, count, date_created, date_last_used "
      "FROM autofill "
      "ORDER BY date_last_used DESC "
      "LIMIT ?"));
  if (!s.is_valid()) {
    bridge_->NotifyItemFailed(user_data_importer::AUTOFILL_FORM_DATA,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }
  s.BindInt(0, kMaxAutofillEntries);

  std::vector<ImporterAutofillFormDataEntry> entries;
  while (s.Step() && !cancelled()) {
    ImporterAutofillFormDataEntry entry;
    entry.name = s.ColumnString16(0);
    entry.value = s.ColumnString16(1);
    if (entry.name.empty() || entry.value.empty()) {
      continue;
    }
    entry.times_used = std::max(1, s.ColumnInt(2));
    // Autofill times are time_t seconds.
    entry.first_used = base::Time::FromTimeT(s.ColumnInt64(3));
    entry.last_used = base::Time::FromTimeT(s.ColumnInt64(4));
    entries.push_back(std::move(entry));
  }
  if (!entries.empty() && !cancelled()) {
    bridge_->SetAutofillFormData(entries);
  }
}

void ChromiumImporter::ImportPasswords() {
  std::vector<ImportedEncryptedLogin> logins;
  ReadLoginDatabase("Login Data", &logins);
  ReadLoginDatabase("Login Data For Account", &logins);
  if (!logins.empty() && !cancelled()) {
    bridge_->SetEncryptedLogins(logins);
  }
}

void ChromiumImporter::ReadLoginDatabase(
    std::string_view name,
    std::vector<ImportedEncryptedLogin>* logins) {
  if (logins->size() >= kMaxLogins) {
    return;
  }
  base::expected<std::unique_ptr<sql::Database>, ChromiumFileSnapshot::Error>
      db = snapshot_->OpenSqliteCopy(name, kMaxLoginDbBytes);
  if (!db.has_value()) {
    ReportSnapshotError(user_data_importer::PASSWORDS, db.error());
    return;
  }
  // The newest of the row's times decides between rows for the same login.
  // Older schemas lack some of these columns.
  std::string recency = "0";
  for (base::cstring_view column :
       {base::cstring_view("date_created"),
        base::cstring_view("date_last_used"),
        base::cstring_view("date_password_modified")}) {
    if ((*db)->DoesColumnExist("logins", column)) {
      recency = base::StrCat({"MAX(", recency, ", IFNULL(", column, ", 0))"});
    }
  }
  sql::Statement s((*db)->GetUniqueStatement(base::StrCat(
      {"SELECT origin_url, signon_realm, username_value, password_value, "
       "blacklisted_by_user, scheme, ",
       recency, " FROM logins LIMIT ?"})));
  if (!s.is_valid()) {
    bridge_->NotifyItemFailed(user_data_importer::PASSWORDS,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }
  s.BindInt64(0, static_cast<int64_t>(kMaxLogins - logins->size()));

  while (s.Step() && !cancelled()) {
    std::string_view origin_url = s.ColumnStringView(0);
    std::string_view signon_realm = s.ColumnStringView(1);
    std::string_view username = s.ColumnStringView(2);
    if (origin_url.size() > kMaxEncryptedLoginUrlBytes ||
        signon_realm.size() > kMaxEncryptedLoginUrlBytes ||
        username.size() > kMaxEncryptedLoginUsernameChars) {
      continue;
    }
    ImportedEncryptedLogin login;
    login.origin_url = std::string(origin_url);
    login.signon_realm = std::string(signon_realm);
    login.username = base::UTF8ToUTF16(username);
    // Still encrypted: copied as is, never inspected here.
    base::span<const uint8_t> password_value = s.ColumnBlob(3);
    login.encrypted_password.assign(password_value.begin(),
                                    password_value.end());
    login.blocked_by_user = s.ColumnBool(4);
    login.scheme = s.ColumnInt(5);
    login.recency = s.ColumnInt64(6);
    // The browser drops malformed rows too; don't send them.
    if (!IsWellFormedEncryptedLogin(login)) {
      continue;
    }
    logins->push_back(std::move(login));
  }
}

void ChromiumImporter::ImportFavicons(const std::vector<GURL>& page_urls) {
  if (page_urls.empty()) {
    return;
  }
  base::expected<std::unique_ptr<sql::Database>, ChromiumFileSnapshot::Error>
      db = snapshot_->OpenSqliteCopy("Favicons", kMaxFaviconsDbBytes);
  if (!db.has_value()) {
    // Favicons are a nicety: the bookmarks are already imported, so a missing
    // or busy Favicons file is not reported as a failure.
    return;
  }

  sql::Statement s(
      (*db)->GetUniqueStatement("SELECT f.id, f.url, b.image_data "
                                "FROM icon_mapping m "
                                "JOIN favicons f ON f.id = m.icon_id "
                                "JOIN favicon_bitmaps b ON b.icon_id = f.id "
                                "WHERE m.page_url = ? AND f.icon_type = ? "
                                "ORDER BY ABS(b.width - 16) ASC, b.width DESC "
                                "LIMIT 1"));
  if (!s.is_valid()) {
    return;
  }

  favicon_base::FaviconUsageDataList favicons;
  // Icon id -> index in `favicons`, so a shared icon is sent once.
  std::map<int64_t, size_t> icon_index;
  std::set<GURL> seen_urls;
  for (const GURL& page_url : page_urls) {
    if (cancelled() || favicons.size() >= kMaxFavicons) {
      break;
    }
    if (!page_url.SchemeIsHTTPOrHTTPS() || !seen_urls.insert(page_url).second) {
      continue;
    }
    s.Reset(/*clear_bound_vars=*/true);
    s.BindString(0, page_url.spec());
    s.BindInt(1, kFaviconIconType);
    if (!s.Step()) {
      continue;
    }
    const int64_t icon_id = s.ColumnInt64(0);
    if (auto it = icon_index.find(icon_id); it != icon_index.end()) {
      favicons[it->second].urls.insert(page_url);
      continue;
    }
    GURL icon_url(s.ColumnStringView(1));
    if (!icon_url.is_valid()) {
      continue;
    }
    std::optional<std::vector<uint8_t>> png =
        importer::ReencodeFavicon(s.ColumnBlob(2));
    if (!png) {
      continue;
    }
    favicon_base::FaviconUsageData usage;
    usage.favicon_url = std::move(icon_url);
    usage.png_data = std::move(*png);
    usage.urls.insert(page_url);
    favicons.push_back(std::move(usage));
    icon_index[icon_id] = favicons.size() - 1;
  }

  if (!favicons.empty() && !cancelled()) {
    bridge_->SetFavicons(favicons);
  }
}
