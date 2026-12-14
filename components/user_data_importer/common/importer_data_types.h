// Copyright 2013 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_USER_DATA_IMPORTER_COMMON_IMPORTER_DATA_TYPES_H_
#define COMPONENTS_USER_DATA_IMPORTER_COMMON_IMPORTER_DATA_TYPES_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/user_data_importer/common/importer_type.h"
#include "url/gurl.h"

// Types needed for importing data from other browsers and the Google Toolbar.
namespace user_data_importer {

// An enumeration of the type of data that can be imported.
enum ImportItem {
  NONE = 0,
  HISTORY = 1 << 0,
  FAVORITES = 1 << 1,
  COOKIES = 1 << 2,  // Not supported yet.
  PASSWORDS = 1 << 3,
  SEARCH_ENGINES = 1 << 4,
  HOME_PAGE = 1 << 5,
  AUTOFILL_FORM_DATA = 1 << 6,
  ALL = (1 << 7) - 1,     // The items available to the legacy importer.
  READING_LIST = 1 << 7,  // Safari export ZIP, handled in the browser.
};

// Information about a profile needed by an importer to do import work.
struct SourceProfile {
  SourceProfile();
  SourceProfile(const SourceProfile& other);
  ~SourceProfile();

  std::u16string importer_name;
  ImporterType importer_type;
  base::FilePath source_path;
  base::FilePath app_path;
  uint16_t services_supported;  // Bitmask of ImportItem.
  // The application locale. Stored because we can only access it from the UI
  // thread on the browser process. This is only used by the Firefox importer.
  std::string locale;
  std::u16string profile;

  // Chromium-family sources only (TYPE_CHROMIUM); empty otherwise.
  //
  // Registry id of the source browser ("chrome", "brave", ...).
  std::string browser_id;
  // The profile's directory inside the browser's user data directory
  // ("Default", "Profile 1"); "." for a profile stored at the root.
  // `browser_id` + `profile_dir` is the import ledger's source key.
  std::string profile_dir;
  // The account the source profile is signed in to, shown only so the user
  // can recognize the profile. Never used to sign in.
  std::u16string account_label;
  // From the target profile's import ledger: only bookmarks added and history
  // visited after these times are read again. Null on a first import.
  base::Time bookmarks_watermark;
  base::Time history_watermark;
  // Native workspace profile moves refuse incomplete source snapshots.
  bool require_complete_copy = false;
  // A private, browser-owned directory the import process copies source
  // files into; the browser deletes it when the import ends.
  base::FilePath snapshot_dir;

  // Browser-process only: set by discovery, not sent to the utility process.
  //
  // True for the browser's last-used profile.
  bool last_used = false;
  // True if the source browser was running when discovery ran. Its files are
  // copied before reading, but a running browser may not have flushed them.
  bool source_running = false;
};

// Contains information needed for importing search engine urls.
struct SearchEngineInfo {
  friend bool operator==(const SearchEngineInfo& a,
                         const SearchEngineInfo& b) = default;
  // |url| is a string instead of a GURL since it may not actually be a valid
  // GURL directly (e.g. for "http://%s.com").
  std::u16string url;
  std::u16string keyword;
  std::u16string display_name;
};

// Contains the information read from the IE7/IE8 Storage2 key in the registry.
struct ImporterIE7PasswordInfo {
  ImporterIE7PasswordInfo();
  ImporterIE7PasswordInfo(const ImporterIE7PasswordInfo& other);
  ~ImporterIE7PasswordInfo();
  ImporterIE7PasswordInfo& operator=(const ImporterIE7PasswordInfo& other);

  // Hash of the url.
  std::u16string url_hash;

  // Encrypted data containing the username, password and some more
  // undocumented fields.
  std::vector<unsigned char> encrypted_data;

  // When the login was imported.
  base::Time date_created;
};

// Represents information about an imported password form.
struct ImportedPasswordForm {
  // Enum to differentiate between HTML form based authentication, and dialogs
  // using basic or digest schemes. Default is kHtml.
  enum class Scheme {
    kHtml,
    kBasic,
  };

  ImportedPasswordForm();
  ImportedPasswordForm(const ImportedPasswordForm& other);
  ImportedPasswordForm(ImportedPasswordForm&& other) noexcept;
  ImportedPasswordForm& operator=(const ImportedPasswordForm& other);
  ImportedPasswordForm& operator=(ImportedPasswordForm&& other);
  ~ImportedPasswordForm();

  Scheme scheme = Scheme::kHtml;
  std::string signon_realm;
  GURL url;
  GURL action;
  std::u16string username_element;
  std::u16string username_value;
  std::u16string password_element;
  std::u16string password_value;
  bool blocked_by_user = false;
};

// Mapped to history::VisitSource after import in the browser.
enum VisitSource {
  VISIT_SOURCE_BROWSED = 0,
  VISIT_SOURCE_FIREFOX_IMPORTED = 1,
  VISIT_SOURCE_IE_IMPORTED = 2,
  VISIT_SOURCE_SAFARI_IMPORTED = 3,
  // Chromium-family browsers (TYPE_CHROMIUM). Magican.
  VISIT_SOURCE_BROWSER_IMPORTED = 4,
};

}  // namespace user_data_importer

#endif  // COMPONENTS_USER_DATA_IMPORTER_COMMON_IMPORTER_DATA_TYPES_H_
