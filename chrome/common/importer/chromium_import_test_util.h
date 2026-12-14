// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_IMPORTER_CHROMIUM_IMPORT_TEST_UTIL_H_
#define CHROME_COMMON_IMPORTER_CHROMIUM_IMPORT_TEST_UTIL_H_

#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/time/time.h"

// Synthetic fixture builders for Chromium-family import tests. They write a
// fake browser user data directory (Local State, Bookmarks, History, Web Data,
// Login Data, Favicons, Preferences) under a temporary import root, using the
// subset of each real schema the importer reads.
//
// Nothing here reads a real profile or the real keychain. Encrypted passwords
// use a key the test derives itself (DeriveSafeStorageKeyForTesting), usually
// from the password crypto::apple::FakeKeychainV2 hands out.
namespace importer::test {

// Microseconds since 1601-01-01 UTC, as Chromium stores times on disk.
int64_t ToWebKitMicros(base::Time time);

// One profile entry for Local State's `profile.info_cache`.
struct FixtureProfileInfo {
  std::string dir;
  std::string name;
  std::string user_name;
  bool is_ephemeral = false;
  // Writes a non-empty `managed_user_id`, as Chromium does.
  bool is_supervised = false;
};

// Writes `<user_data_dir>/Local State`. `last_used` and `profiles_order` are
// omitted when empty.
bool WriteLocalState(const base::FilePath& user_data_dir,
                     const std::vector<FixtureProfileInfo>& profiles,
                     std::string_view last_used,
                     const std::vector<std::string>& profiles_order);

// Writes arbitrary bytes as `<user_data_dir>/Local State`, for malformed-file
// tests.
bool WriteRawLocalState(const base::FilePath& user_data_dir,
                        std::string_view contents);

// A bookmark node: a URL when `url` is non-empty, otherwise a folder.
struct FixtureBookmark {
  FixtureBookmark();
  FixtureBookmark(std::string name,
                  std::string url,
                  std::string guid,
                  base::Time date_added);
  FixtureBookmark(const FixtureBookmark&);
  FixtureBookmark& operator=(const FixtureBookmark&);
  ~FixtureBookmark();

  static FixtureBookmark Folder(std::string name,
                                std::string guid,
                                base::Time date_added,
                                std::vector<FixtureBookmark> children);

  std::string name;
  std::string url;
  std::string guid;
  base::Time date_added;
  std::vector<FixtureBookmark> children;
};

struct FixtureHistoryRow {
  std::string url;
  std::string title;
  int visit_count = 1;
  int typed_count = 0;
  base::Time last_visit;
  bool hidden = false;
};

struct FixtureKeyword {
  std::string short_name;
  std::string keyword;
  std::string url;
  int prepopulate_id = 0;
  int starter_pack_id = 0;
  bool created_by_policy = false;
  // Chromium sets this on engines it discovered on sites by itself.
  bool safe_for_autoreplace = false;
  // TemplateURLData::ActiveStatus: 0 unspecified, 1 active, 2 turned off.
  int is_active = 1;
};

struct FixtureAutofillEntry {
  std::string name;
  std::string value;
  base::Time date_created;
  base::Time date_last_used;
  int count = 1;
};

// Chromium's PasswordForm::Scheme values as stored in `logins.scheme`.
enum class FixtureLoginScheme : int {
  kHtml = 0,
  kBasic = 1,
  kDigest = 2,
  kOther = 3,
  kUsernameOnly = 4,
};

struct FixtureLogin {
  FixtureLogin();
  FixtureLogin(const FixtureLogin&);
  FixtureLogin& operator=(const FixtureLogin&);
  ~FixtureLogin();

  std::string origin_url;
  std::string signon_realm;
  std::string username;
  // Encrypted with the profile's key as a "v10" blob unless
  // `raw_password_value` is set.
  std::string password;
  // When set, written to `password_value` as is (for undecryptable rows).
  std::optional<std::vector<uint8_t>> raw_password_value;
  bool blocked_by_user = false;
  FixtureLoginScheme scheme = FixtureLoginScheme::kHtml;
};

struct FixtureFavicon {
  FixtureFavicon();
  FixtureFavicon(const FixtureFavicon&);
  FixtureFavicon& operator=(const FixtureFavicon&);
  ~FixtureFavicon();

  std::string page_url;
  std::string icon_url;
  std::vector<uint8_t> png_data;
  int width = 16;
};

// The macOS Safe Storage key: PBKDF2-HMAC-SHA1(password, "saltysalt", 1003),
// 16 bytes. Mirrors the browser's derivation independently so tests catch a
// drift in either.
std::array<uint8_t, 16> DeriveSafeStorageKeyForTesting(
    std::string_view keychain_password);

// "v10" + AES-128-CBC(key, IV = 16 spaces, PKCS#7 padding).
std::vector<uint8_t> EncryptV10ForTesting(base::span<const uint8_t, 16> key,
                                          std::string_view plaintext);

// A valid 1x1 PNG, for favicon fixtures.
std::vector<uint8_t> TinyPngForTesting();

// Builds one profile directory of a fake browser.
class ChromiumProfileFixture {
 public:
  // `profile_dir` is a directory name ("Default", "Profile 1") or
  // importer::kChromiumRootProfileDir for Opera's root profile.
  ChromiumProfileFixture(const base::FilePath& user_data_dir,
                         std::string_view profile_dir);
  ChromiumProfileFixture(const ChromiumProfileFixture&) = delete;
  ChromiumProfileFixture& operator=(const ChromiumProfileFixture&) = delete;
  ~ChromiumProfileFixture();

  // Creates the profile directory.
  bool Create();

  const base::FilePath& path() const { return path_; }

  // Writes `Bookmarks` (or `AccountBookmarks` when `account` is true). Root
  // names are the ones Chromium writes in English.
  bool WriteBookmarks(const std::vector<FixtureBookmark>& bookmark_bar,
                      const std::vector<FixtureBookmark>& other,
                      const std::vector<FixtureBookmark>& synced,
                      bool account = false);
  // Writes arbitrary bytes as `Bookmarks`.
  bool WriteRawBookmarks(std::string_view contents);

  bool WriteHistory(const std::vector<FixtureHistoryRow>& rows);
  bool WriteHistoryVisits(const std::vector<base::Time>& visits);

  // Writes `Web Data` with the `keywords` and `autofill` tables.
  bool WriteWebData(const std::vector<FixtureKeyword>& keywords,
                    const std::vector<FixtureAutofillEntry>& autofill);

  // Writes `Login Data` (or `Login Data For Account`), encrypting each
  // password with `key`.
  bool WriteLogins(const std::vector<FixtureLogin>& logins,
                   base::span<const uint8_t, 16> key,
                   bool account = false);

  bool WriteFavicons(const std::vector<FixtureFavicon>& favicons);

  // Writes `Preferences` with the home page settings.
  bool WritePreferences(std::string_view homepage, bool homepage_is_newtabpage);

  // Writes arbitrary bytes to `name` inside the profile (corrupt-file tests).
  bool WriteRawFile(std::string_view name, std::string_view contents);

 private:
  base::FilePath path_;
};

}  // namespace importer::test

#endif  // CHROME_COMMON_IMPORTER_CHROMIUM_IMPORT_TEST_UTIL_H_
