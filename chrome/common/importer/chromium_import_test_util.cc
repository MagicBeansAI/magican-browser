// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/importer/chromium_import_test_util.h"

#include <utility>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "chrome/common/importer/chromium_browser_registry.h"
#include "crypto/aes_cbc.h"
#include "crypto/kdf.h"
#include "crypto/subtle_passkey.h"
#include "sql/database.h"
#include "sql/statement.h"
#include "sql/test/test_helpers.h"

namespace importer::test {

namespace {

constexpr auto kSalt =
    std::to_array<uint8_t>({'s', 'a', 'l', 't', 'y', 's', 'a', 'l', 't'});
constexpr uint32_t kIterations = 1003;

std::string WebKitString(base::Time time) {
  return base::NumberToString(ToWebKitMicros(time));
}

base::ListValue BookmarkChildren(const std::vector<FixtureBookmark>& nodes,
                                 int* next_id);

base::DictValue BookmarkNode(const FixtureBookmark& node, int* next_id) {
  base::DictValue dict;
  dict.Set("id", base::NumberToString((*next_id)++));
  dict.Set("guid", node.guid);
  dict.Set("name", node.name);
  dict.Set("date_added", WebKitString(node.date_added));
  if (node.url.empty()) {
    dict.Set("type", "folder");
    dict.Set("date_modified", WebKitString(node.date_added));
    dict.Set("children", BookmarkChildren(node.children, next_id));
  } else {
    dict.Set("type", "url");
    dict.Set("url", node.url);
  }
  return dict;
}

base::ListValue BookmarkChildren(const std::vector<FixtureBookmark>& nodes,
                                 int* next_id) {
  base::ListValue list;
  for (const FixtureBookmark& node : nodes) {
    list.Append(BookmarkNode(node, next_id));
  }
  return list;
}

base::DictValue BookmarkRoot(std::string_view name,
                             std::string_view guid,
                             const std::vector<FixtureBookmark>& children,
                             int* next_id) {
  base::DictValue root;
  root.Set("id", base::NumberToString((*next_id)++));
  root.Set("guid", guid);
  root.Set("name", name);
  root.Set("type", "folder");
  root.Set("date_added", "13300000000000000");
  root.Set("date_modified", "0");
  root.Set("children", BookmarkChildren(children, next_id));
  return root;
}

bool WriteJsonFile(const base::FilePath& path, const base::DictValue& dict) {
  std::optional<std::string> json = base::WriteJson(dict);
  return json && base::WriteFile(path, *json);
}

}  // namespace

int64_t ToWebKitMicros(base::Time time) {
  return time.ToDeltaSinceWindowsEpoch().InMicroseconds();
}

bool WriteLocalState(const base::FilePath& user_data_dir,
                     const std::vector<FixtureProfileInfo>& profiles,
                     std::string_view last_used,
                     const std::vector<std::string>& profiles_order) {
  base::DictValue info_cache;
  for (const FixtureProfileInfo& profile : profiles) {
    base::DictValue entry;
    entry.Set("name", profile.name);
    entry.Set("user_name", profile.user_name);
    entry.Set("avatar_icon", "chrome://theme/IDR_PROFILE_AVATAR_26");
    entry.Set("is_ephemeral", profile.is_ephemeral);
    // The key Chromium's ProfileAttributesStorage writes.
    entry.Set("managed_user_id",
              profile.is_supervised ? "supervised-fixture" : "");
    info_cache.Set(profile.dir, std::move(entry));
  }

  base::DictValue profile_dict;
  profile_dict.Set("info_cache", std::move(info_cache));
  if (!last_used.empty()) {
    profile_dict.Set("last_used", last_used);
  }
  if (!profiles_order.empty()) {
    base::ListValue order;
    for (const std::string& dir : profiles_order) {
      order.Append(dir);
    }
    profile_dict.Set("profiles_order", std::move(order));
  }

  base::DictValue local_state;
  local_state.Set("profile", std::move(profile_dict));
  return base::CreateDirectory(user_data_dir) &&
         WriteJsonFile(user_data_dir.AppendASCII("Local State"), local_state);
}

bool WriteRawLocalState(const base::FilePath& user_data_dir,
                        std::string_view contents) {
  return base::CreateDirectory(user_data_dir) &&
         base::WriteFile(user_data_dir.AppendASCII("Local State"), contents);
}

FixtureBookmark::FixtureBookmark() = default;

FixtureBookmark::FixtureBookmark(std::string name,
                                 std::string url,
                                 std::string guid,
                                 base::Time date_added)
    : name(std::move(name)),
      url(std::move(url)),
      guid(std::move(guid)),
      date_added(date_added) {}

FixtureBookmark::FixtureBookmark(const FixtureBookmark&) = default;
FixtureBookmark& FixtureBookmark::operator=(const FixtureBookmark&) = default;
FixtureBookmark::~FixtureBookmark() = default;

// static
FixtureBookmark FixtureBookmark::Folder(std::string name,
                                        std::string guid,
                                        base::Time date_added,
                                        std::vector<FixtureBookmark> children) {
  FixtureBookmark folder(std::move(name), std::string(), std::move(guid),
                         date_added);
  folder.children = std::move(children);
  return folder;
}

FixtureLogin::FixtureLogin() = default;
FixtureLogin::FixtureLogin(const FixtureLogin&) = default;
FixtureLogin& FixtureLogin::operator=(const FixtureLogin&) = default;
FixtureLogin::~FixtureLogin() = default;

FixtureFavicon::FixtureFavicon() = default;
FixtureFavicon::FixtureFavicon(const FixtureFavicon&) = default;
FixtureFavicon& FixtureFavicon::operator=(const FixtureFavicon&) = default;
FixtureFavicon::~FixtureFavicon() = default;

std::array<uint8_t, 16> DeriveSafeStorageKeyForTesting(
    std::string_view keychain_password) {
  std::array<uint8_t, 16> key;
  crypto::kdf::Pbkdf2HmacSha1({.iterations = kIterations},
                              base::as_byte_span(keychain_password), kSalt, key,
                              crypto::SubtlePassKey::ForTesting());
  return key;
}

std::vector<uint8_t> EncryptV10ForTesting(base::span<const uint8_t, 16> key,
                                          std::string_view plaintext) {
  std::array<uint8_t, crypto::aes_cbc::kBlockSize> iv;
  iv.fill(' ');
  std::vector<uint8_t> ciphertext =
      crypto::aes_cbc::Encrypt(key, iv, base::as_byte_span(plaintext));
  std::vector<uint8_t> blob = {'v', '1', '0'};
  blob.insert(blob.end(), ciphertext.begin(), ciphertext.end());
  return blob;
}

std::vector<uint8_t> TinyPngForTesting() {
  // A 1x1 transparent RGBA PNG.
  return {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00,
          0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01,
          0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F,
          0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41,
          0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00,
          0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49,
          0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
}

ChromiumProfileFixture::ChromiumProfileFixture(
    const base::FilePath& user_data_dir,
    std::string_view profile_dir)
    : path_(profile_dir == importer::kChromiumRootProfileDir
                ? user_data_dir
                : user_data_dir.AppendASCII(profile_dir)) {}

ChromiumProfileFixture::~ChromiumProfileFixture() = default;

bool ChromiumProfileFixture::Create() {
  return base::CreateDirectory(path_);
}

bool ChromiumProfileFixture::WriteBookmarks(
    const std::vector<FixtureBookmark>& bookmark_bar,
    const std::vector<FixtureBookmark>& other,
    const std::vector<FixtureBookmark>& synced,
    bool account) {
  int next_id = 1;
  base::DictValue roots;
  roots.Set("bookmark_bar", BookmarkRoot("Bookmarks bar",
                                         "0bc5d13f-2cba-5d74-951f-3f233fe6c908",
                                         bookmark_bar, &next_id));
  roots.Set("other", BookmarkRoot("Other bookmarks",
                                  "82b081ec-3dd3-529c-8475-ab6c344590dd", other,
                                  &next_id));
  roots.Set("synced", BookmarkRoot("Mobile bookmarks",
                                   "4cf2e351-0e85-532b-bb37-df045d8f8d0f",
                                   synced, &next_id));

  base::DictValue file;
  // Chromium ignores a wrong checksum on load; the importer never checks it.
  file.Set("checksum", "00000000000000000000000000000000");
  file.Set("roots", std::move(roots));
  file.Set("version", 1);
  return WriteJsonFile(
      path_.AppendASCII(account ? "AccountBookmarks" : "Bookmarks"), file);
}

bool ChromiumProfileFixture::WriteRawBookmarks(std::string_view contents) {
  return WriteRawFile("Bookmarks", contents);
}

bool ChromiumProfileFixture::WriteHistory(
    const std::vector<FixtureHistoryRow>& rows) {
  sql::Database db(sql::test::kTestTag);
  if (!db.Open(path_.AppendASCII("History")) ||
      !db.Execute("CREATE TABLE urls("
                  "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                  "url LONGVARCHAR,"
                  "title LONGVARCHAR,"
                  "visit_count INTEGER DEFAULT 0 NOT NULL,"
                  "typed_count INTEGER DEFAULT 0 NOT NULL,"
                  "last_visit_time INTEGER NOT NULL,"
                  "hidden INTEGER DEFAULT 0 NOT NULL)")) {
    return false;
  }
  for (const FixtureHistoryRow& row : rows) {
    sql::Statement s(db.GetUniqueStatement(
        "INSERT INTO urls (url, title, visit_count, typed_count, "
        "last_visit_time, hidden) VALUES (?, ?, ?, ?, ?, ?)"));
    s.BindString(0, row.url);
    s.BindString(1, row.title);
    s.BindInt(2, row.visit_count);
    s.BindInt(3, row.typed_count);
    s.BindInt64(4, ToWebKitMicros(row.last_visit));
    s.BindBool(5, row.hidden);
    if (!s.Run()) {
      return false;
    }
  }
  return true;
}

bool ChromiumProfileFixture::WriteHistoryVisits(
    const std::vector<base::Time>& visits) {
  sql::Database db(sql::test::kTestTag);
  if (!db.Open(path_.AppendASCII("History")) ||
      !db.Execute(
          "CREATE TABLE visits(url INTEGER NOT NULL, "
          "visit_time INTEGER NOT NULL, transition INTEGER NOT NULL)")) {
    return false;
  }
  for (const auto& time : visits) {
    sql::Statement statement(db.GetUniqueStatement(
        "INSERT INTO visits(url, visit_time, transition) VALUES (1, ?, 0)"));
    statement.BindInt64(0, ToWebKitMicros(time));
    if (!statement.Run()) {
      return false;
    }
  }
  return true;
}

bool ChromiumProfileFixture::WriteWebData(
    const std::vector<FixtureKeyword>& keywords,
    const std::vector<FixtureAutofillEntry>& autofill) {
  sql::Database db(sql::test::kTestTag);
  if (!db.Open(path_.AppendASCII("Web Data")) ||
      !db.Execute("CREATE TABLE keywords ("
                  "id INTEGER PRIMARY KEY,"
                  "short_name VARCHAR NOT NULL,"
                  "keyword VARCHAR NOT NULL,"
                  "favicon_url VARCHAR NOT NULL,"
                  "url VARCHAR NOT NULL,"
                  "safe_for_autoreplace INTEGER,"
                  "prepopulate_id INTEGER DEFAULT 0,"
                  "created_by_policy INTEGER DEFAULT 0,"
                  "is_active INTEGER DEFAULT 0,"
                  "starter_pack_id INTEGER DEFAULT 0)") ||
      !db.Execute("CREATE TABLE autofill ("
                  "name VARCHAR,"
                  "value VARCHAR,"
                  "value_lower VARCHAR,"
                  "date_created INTEGER DEFAULT 0,"
                  "date_last_used INTEGER DEFAULT 0,"
                  "count INTEGER DEFAULT 1,"
                  "PRIMARY KEY (name, value))")) {
    return false;
  }
  for (const FixtureKeyword& keyword : keywords) {
    sql::Statement s(db.GetUniqueStatement(
        "INSERT INTO keywords (short_name, keyword, favicon_url, url, "
        "prepopulate_id, created_by_policy, starter_pack_id, "
        "safe_for_autoreplace, is_active) "
        "VALUES (?, ?, '', ?, ?, ?, ?, ?, ?)"));
    s.BindString(0, keyword.short_name);
    s.BindString(1, keyword.keyword);
    s.BindString(2, keyword.url);
    s.BindInt(3, keyword.prepopulate_id);
    s.BindBool(4, keyword.created_by_policy);
    s.BindInt(5, keyword.starter_pack_id);
    s.BindBool(6, keyword.safe_for_autoreplace);
    s.BindInt(7, keyword.is_active);
    if (!s.Run()) {
      return false;
    }
  }
  for (const FixtureAutofillEntry& entry : autofill) {
    sql::Statement s(db.GetUniqueStatement(
        "INSERT INTO autofill (name, value, value_lower, date_created, "
        "date_last_used, count) VALUES (?, ?, ?, ?, ?, ?)"));
    s.BindString(0, entry.name);
    s.BindString(1, entry.value);
    s.BindString(2, entry.value);
    // Chromium stores autofill times as time_t seconds.
    s.BindInt64(3, entry.date_created.ToTimeT());
    s.BindInt64(4, entry.date_last_used.ToTimeT());
    s.BindInt(5, entry.count);
    if (!s.Run()) {
      return false;
    }
  }
  return true;
}

bool ChromiumProfileFixture::WriteLogins(
    const std::vector<FixtureLogin>& logins,
    base::span<const uint8_t, 16> key,
    bool account) {
  sql::Database db(sql::test::kTestTag);
  if (!db.Open(path_.AppendASCII(account ? "Login Data For Account"
                                         : "Login Data")) ||
      !db.Execute("CREATE TABLE logins ("
                  "origin_url VARCHAR NOT NULL,"
                  "action_url VARCHAR,"
                  "username_element VARCHAR,"
                  "username_value VARCHAR,"
                  "password_element VARCHAR,"
                  "password_value BLOB,"
                  "submit_element VARCHAR,"
                  "signon_realm VARCHAR NOT NULL,"
                  "date_created INTEGER NOT NULL DEFAULT 0,"
                  "blacklisted_by_user INTEGER NOT NULL DEFAULT 0,"
                  "scheme INTEGER NOT NULL DEFAULT 0,"
                  "id INTEGER PRIMARY KEY AUTOINCREMENT)")) {
    return false;
  }
  for (const FixtureLogin& login : logins) {
    std::vector<uint8_t> password_value =
        login.raw_password_value ? *login.raw_password_value
                                 : EncryptV10ForTesting(key, login.password);
    sql::Statement s(db.GetUniqueStatement(
        "INSERT INTO logins (origin_url, action_url, username_element, "
        "username_value, password_element, password_value, submit_element, "
        "signon_realm, blacklisted_by_user, scheme) "
        "VALUES (?, '', '', ?, '', ?, '', ?, ?, ?)"));
    s.BindString(0, login.origin_url);
    s.BindString(1, login.username);
    s.BindBlob(2, base::span<const uint8_t>(password_value));
    s.BindString(3, login.signon_realm);
    s.BindBool(4, login.blocked_by_user);
    s.BindInt(5, static_cast<int>(login.scheme));
    if (!s.Run()) {
      return false;
    }
  }
  return true;
}

bool ChromiumProfileFixture::WriteFavicons(
    const std::vector<FixtureFavicon>& favicons) {
  sql::Database db(sql::test::kTestTag);
  if (!db.Open(path_.AppendASCII("Favicons")) ||
      !db.Execute("CREATE TABLE favicons ("
                  "id INTEGER PRIMARY KEY,"
                  "url LONGVARCHAR NOT NULL,"
                  "icon_type INTEGER DEFAULT 1)") ||
      !db.Execute("CREATE TABLE favicon_bitmaps ("
                  "id INTEGER PRIMARY KEY,"
                  "icon_id INTEGER NOT NULL,"
                  "last_updated INTEGER DEFAULT 0,"
                  "image_data BLOB,"
                  "width INTEGER DEFAULT 0,"
                  "height INTEGER DEFAULT 0,"
                  "last_requested INTEGER DEFAULT 0)") ||
      !db.Execute("CREATE TABLE icon_mapping ("
                  "id INTEGER PRIMARY KEY,"
                  "page_url LONGVARCHAR NOT NULL,"
                  "icon_id INTEGER,"
                  "page_url_type INTEGER DEFAULT 0)")) {
    return false;
  }
  int64_t icon_id = 0;
  for (const FixtureFavicon& favicon : favicons) {
    ++icon_id;
    sql::Statement icon(db.GetUniqueStatement(
        "INSERT INTO favicons (id, url, icon_type) VALUES (?, ?, 1)"));
    icon.BindInt64(0, icon_id);
    icon.BindString(1, favicon.icon_url);
    sql::Statement bitmap(db.GetUniqueStatement(
        "INSERT INTO favicon_bitmaps (icon_id, image_data, width, height) "
        "VALUES (?, ?, ?, ?)"));
    bitmap.BindInt64(0, icon_id);
    bitmap.BindBlob(1, base::span<const uint8_t>(favicon.png_data));
    bitmap.BindInt(2, favicon.width);
    bitmap.BindInt(3, favicon.width);
    sql::Statement mapping(db.GetUniqueStatement(
        "INSERT INTO icon_mapping (page_url, icon_id) VALUES (?, ?)"));
    mapping.BindString(0, favicon.page_url);
    mapping.BindInt64(1, icon_id);
    if (!icon.Run() || !bitmap.Run() || !mapping.Run()) {
      return false;
    }
  }
  return true;
}

bool ChromiumProfileFixture::WritePreferences(std::string_view homepage,
                                              bool homepage_is_newtabpage) {
  base::DictValue prefs;
  prefs.Set("homepage", homepage);
  prefs.Set("homepage_is_newtabpage", homepage_is_newtabpage);
  return WriteJsonFile(path_.AppendASCII("Preferences"), prefs);
}

bool ChromiumProfileFixture::WriteRawFile(std::string_view name,
                                          std::string_view contents) {
  return base::WriteFile(path_.AppendASCII(name), contents);
}

}  // namespace importer::test
