// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_importer.h"

#include <map>
#include <optional>
#include <set>
#include <utility>

#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/common/importer/importer_bridge.h"
#include "chrome/utility/importer/chromium_file_snapshot.h"
#include "components/favicon_base/favicon_usage_data.h"
#include "components/strings/grit/components_strings.h"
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

// Snapshot directories older than this are leftovers from a crashed import.
// Imports run one at a time, so a live one is never this old in practice.
constexpr base::TimeDelta kStaleSnapshotAge = base::Hours(6);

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
  explicit BookmarkWalker(std::vector<ImportedBookmarkEntry>* out)
      : out_(out) {}

  // JSONReader limits nesting depth, which bounds this recursion.
  void Walk(const base::DictValue& folder,
            const std::vector<std::u16string>& path,
            bool in_toolbar) {
    const base::ListValue* children = folder.FindList("children");
    if (!children) {
      return;
    }
    for (const base::Value& child_value : *children) {
      if (out_->size() >= kMaxBookmarks) {
        return;
      }
      const base::DictValue* child = child_value.GetIfDict();
      if (!child) {
        continue;
      }
      const std::string* type = child->FindString("type");
      const std::string* name = child->FindString("name");
      std::u16string title = name ? base::UTF8ToUTF16(*name) : std::u16string();
      if (type && *type == "url") {
        const std::string* url = child->FindString("url");
        if (!url) {
          continue;
        }
        GURL gurl(*url);
        if (!gurl.is_valid()) {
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
      }
    }
  }

 private:
  const raw_ptr<std::vector<ImportedBookmarkEntry>> out_;
};

}  // namespace

ChromiumImporter::ChromiumImporter() = default;

ChromiumImporter::~ChromiumImporter() = default;

void ChromiumImporter::StartImport(
    const user_data_importer::SourceProfile& source_profile,
    uint16_t items,
    ImporterBridge* bridge) {
  bridge_ = bridge;
  source_profile_ = source_profile;
  items_ = items;

  bridge_->NotifyStarted();

  ChromiumFileSnapshot::SweepStale(kStaleSnapshotAge, temp_root_for_testing_);
  snapshot_ =
      std::make_unique<ChromiumFileSnapshot>(source_profile.source_path);
  if (!snapshot_->Init(temp_root_for_testing_)) {
    snapshot_.reset();
  }

  RunItem(user_data_importer::FAVORITES, &ChromiumImporter::ImportBookmarks);

  // Delete the copies before reporting the end of the import.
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

void ChromiumImporter::ImportBookmarks() {
  std::vector<ImportedBookmarkEntry> bookmarks;
  ReadBookmarksFile("Bookmarks", &bookmarks);
  ReadBookmarksFile("AccountBookmarks", &bookmarks);
  if (bookmarks.empty() || cancelled()) {
    return;
  }
  bridge_->AddBookmarks(bookmarks, GetImportFolderName());
  ImportFavicons(bookmarks);
}

void ChromiumImporter::ReadBookmarksFile(
    std::string_view name,
    std::vector<ImportedBookmarkEntry>* bookmarks) {
  base::expected<std::string, ChromiumFileSnapshot::Error> contents =
      snapshot_->ReadSmallFile(name, kMaxBookmarksFileBytes);
  if (!contents.has_value()) {
    ReportSnapshotError(user_data_importer::FAVORITES, contents.error());
    return;
  }
  std::optional<base::DictValue> file =
      base::JSONReader::ReadDict(*contents, base::JSON_PARSE_RFC);
  const base::DictValue* roots = file ? file->FindDict("roots") : nullptr;
  if (!roots) {
    bridge_->NotifyItemFailed(user_data_importer::FAVORITES,
                              importer::ImportItemError::kSourceMalformed);
    return;
  }

  BookmarkWalker walker(bookmarks);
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
}

void ChromiumImporter::ImportFavicons(
    const std::vector<ImportedBookmarkEntry>& bookmarks) {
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
  for (const ImportedBookmarkEntry& bookmark : bookmarks) {
    if (cancelled() || favicons.size() >= kMaxFavicons) {
      break;
    }
    if (bookmark.is_folder || !bookmark.url.SchemeIsHTTPOrHTTPS() ||
        !seen_urls.insert(bookmark.url).second) {
      continue;
    }
    s.Reset(/*clear_bound_vars=*/true);
    s.BindString(0, bookmark.url.spec());
    s.BindInt(1, kFaviconIconType);
    if (!s.Step()) {
      continue;
    }
    const int64_t icon_id = s.ColumnInt64(0);
    if (auto it = icon_index.find(icon_id); it != icon_index.end()) {
      favicons[it->second].urls.insert(bookmark.url);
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
    usage.urls.insert(bookmark.url);
    favicons.push_back(std::move(usage));
    icon_index[icon_id] = favicons.size() - 1;
  }

  if (!favicons.empty() && !cancelled()) {
    bridge_->SetFavicons(favicons);
  }
}
