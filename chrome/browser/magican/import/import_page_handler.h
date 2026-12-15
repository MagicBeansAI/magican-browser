// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PAGE_HANDLER_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PAGE_HANDLER_H_

#include <stdint.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/magican/import/import_plan.h"
#include "chrome/browser/magican/import/import_run.h"
#include "chrome/browser/magican/import/import_types.h"
#include "components/user_data_importer/common/importer_data_types.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "ui/shell_dialogs/select_file_dialog.h"

class Profile;

namespace password_manager {
struct ImportResults;
}

namespace content {
class RenderFrameHost;
}  // namespace content

namespace magican {

// The native side of magican://import (design appendix A): the page's
// `chrome.send('magicanInvoke', [callback_id, method, args?])`, answered
// once with cr.webUIResponse, plus the `import-progress` and
// `import-finished` events.
//
// Only the page's own primary main frame on the import origin is answered.
// Methods that change anything run only after a real user gesture on that
// frame (ConsumeTransientUserActivation()); no browser.sock method or
// automation lane reaches this handler (design section 7).
//
// This class is the only one that can construct
// base::PassKey<ImportPageHandler>, which ChromiumPasswordImportSession::
// CreateAfterUserConsent() requires. It makes one only in import_start, after
// consuming the click on the consent step and only for
// `passwords: "consented"`; the key goes to that one ImportRun.
//
// Rejections carry a code only ({code}), never text.
class ImportPageHandler : public content::WebUIMessageHandler,
                          public browser_import::ImportRunRegistry::Page,
                          private content::WebContentsObserver,
                          private ui::SelectFileDialog::Listener {
 public:
  explicit ImportPageHandler(Profile* profile);
  ImportPageHandler(const ImportPageHandler&) = delete;
  ImportPageHandler& operator=(const ImportPageHandler&) = delete;
  ~ImportPageHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptDisallowed() override;

  // browser_import::ImportRunRegistry::Page:
  const base::FilePath& GetPageProfilePath() const override;
  void OnImportEvent(std::string_view name,
                     const base::DictValue& payload) override;

  // What discovery found, off the UI thread.
  struct Discovery {
    Discovery();
    Discovery(Discovery&&);
    Discovery& operator=(Discovery&&);
    ~Discovery();

    std::vector<user_data_importer::SourceProfile> profiles;
    std::string default_browser_bundle_id;
    std::string safari_disk_access;
  };

 private:
  void HandleReturnToWelcome(const base::ListValue& args);
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void RelaunchAndResume(const base::Value& callback_id,
                         content::RenderFrameHost* frame);

  void HandleInvoke(const base::ListValue& args);
  // The page's primary main frame on the import origin, or null.
  content::RenderFrameHost* PageFrame();
  void Reject(const base::Value& callback_id, browser_import::ErrorCode code);

  struct PickedFile {
    std::string kind;
    base::FilePath path;
    std::optional<user_data_importer::SourceProfile> source;
  };

  void PickFile(base::Value callback_id,
                const base::DictValue& args,
                content::RenderFrameHost* frame);
  void FileSelected(const ui::SelectedFileInfo& file, int index) override;
  void FileSelectionCanceled() override;
  void CloseFileDialog();
  void OnPickedFileChecked(base::Value callback_id,
                           std::string kind,
                           base::FilePath path,
                           bool valid);

  struct CsvImport;
  void StartCsv(base::Value callback_id,
                const base::DictValue& args,
                content::RenderFrameHost* frame);
  void BeginCsv(base::Value callback_id, Profile* target);
  void ImportCsvFile(base::Value callback_id);
  void OnCsvResult(base::Value callback_id,
                   bool resolving,
                   const password_manager::ImportResults& results);
  void DeleteCsv(base::Value callback_id,
                 const base::DictValue& args,
                 content::RenderFrameHost* frame);
  void OnCsvDeleted(base::Value callback_id, bool deleted);

  void GetSources(base::Value callback_id);
  void OnDiscovered(base::Value callback_id, Discovery discovery);
  void ScanSource(const base::Value& callback_id, const base::DictValue& args);
  void GetPlan(base::Value callback_id, const base::DictValue& args);
  void OnPlanReady(base::Value callback_id,
                   uint64_t request,
                   browser_import::ImportPlan plan);
  void Start(const base::Value& callback_id,
             const base::DictValue& args,
             content::RenderFrameHost* frame);
  void CancelImport(const base::Value& callback_id,
                    const base::DictValue& args);
  void GetSession(const base::Value& callback_id);
  void ResolveConflicts(const base::Value& callback_id,
                        const base::DictValue& args,
                        content::RenderFrameHost* frame);
  void OnConflictsResolved(base::Value callback_id,
                           std::optional<base::DictValue> row);
  void SetDefaultBrowser(const base::Value& callback_id,
                         content::RenderFrameHost* frame);

  // The Magican profiles the page may import into; exactly one is current.
  std::vector<browser_import::TargetInfo> ListTargets() const;
  // The discovered profiles of `source_id` ("chromium:<browser id>").
  std::vector<user_data_importer::SourceProfile> ProfilesOfSource(
      std::string_view source_id) const;
  // The plan's sources and targets are still what discovery and the profile
  // list show.
  bool PasswordsSyncEnabledForImport(
      const browser_import::ImportPlan& plan) const;
  bool IsPlanCurrent(const browser_import::ImportPlan& plan) const;
  base::DictValue SourcesValue() const;
  // The registry's current import if this page's profile started it.
  browser_import::ImportRun* OwnRun(const std::string* import_id);

  const raw_ptr<Profile> profile_;
  // Profile::GetPath() returns a copy; GetPageProfilePath() returns this.
  const base::FilePath profile_path_;
  // The last discovery this page document asked for. Plans pick source
  // profiles from it by id; nothing the page sends names a path.
  std::vector<user_data_importer::SourceProfile> discovered_;
  std::string default_browser_bundle_id_;
  std::string safari_disk_access_ = "unknown";
  // The page's one plan (A.4): a newer plan replaces it, a start uses it up.
  std::optional<browser_import::ImportPlan> plan_;
  std::map<std::string, PickedFile, std::less<>> picked_files_;
  std::unique_ptr<CsvImport> csv_;
  scoped_refptr<ui::SelectFileDialog> file_dialog_;
  base::Value file_callback_;
  std::string file_kind_;
  uint64_t plan_requests_ = 0;
  uint64_t plan_applied_ = 0;
  base::WeakPtrFactory<ImportPageHandler> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_PAGE_HANDLER_H_
