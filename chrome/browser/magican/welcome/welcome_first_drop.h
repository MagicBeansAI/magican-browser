// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_FIRST_DROP_H_
#define CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_FIRST_DROP_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/types/expected.h"
#include "base/values.h"
#include "content/public/browser/weak_document_ptr.h"
#include "url/gurl.h"

class Profile;

// The packaged Welcome `firstDrop` port. The renderer names an assistant
// scope, a request and opaque tab offers. The browser binds the offers to the
// exact tab documents before page data reaches the engine's First Drop intake.
// The `finishWelcome` port uses the same scope and the First Drop's task to
// record Finish. These helpers are pure: they check renderer payloads and
// translate engine replies into the bridge's `{ok, value}` /
// `{ok: false, error}` shape.
namespace magican::welcome::first_drop {

inline constexpr std::string_view kStatus = "firstDropStatus";
inline constexpr std::string_view kSubmit = "firstDropSubmit";
inline constexpr std::string_view kOpen = "firstDropOpen";
inline constexpr std::string_view kConnectedApps = "firstDropConnectedApps";
// `finishWelcome.complete` and `finishWelcome.reconcile`
// (AU3.first-days.25/.26).
inline constexpr std::string_view kFinishComplete = "finishWelcomeComplete";
inline constexpr std::string_view kFinishReconcile = "finishWelcomeReconcile";

// Offer ids are issued by the browser. The web caps a status at 12 tabs.
inline constexpr size_t kMaxTabOffers = 12;
inline constexpr size_t kMinCompared = 2;
inline constexpr size_t kMaxCompared = 4;
inline constexpr size_t kMaxTextBytes = 4096;

// One engine HTTP reply. `payload` is the JSON object body, if any.
struct EngineReply {
  EngineReply();
  EngineReply(int http_status, std::optional<base::DictValue> body);
  EngineReply(EngineReply&&);
  EngineReply& operator=(EngineReply&&);
  ~EngineReply();

  int status = 0;
  std::optional<base::DictValue> payload;
};

bool IsOperation(std::string_view operation);
bool IsFinishOperation(std::string_view operation);
bool IsValidRequest(std::string_view operation, const base::DictValue& args);
bool IsOfferId(std::string_view id);

base::expected<base::DictValue, std::string> BuildNoteQuizInput(
    Profile& profile,
    const base::DictValue& args,
    content::WeakDocumentPtr document,
    std::string text);
bool CheckNoteQuizSource(Profile& profile, const base::DictValue& params);

// The tab offers named by a valid submit request, in the order chosen. Empty
// when the request shares no page.
std::vector<std::string> RequestedOfferIds(const base::DictValue& submit);

// Engine paths below the selected loopback engine. Only `ConnectedAppsPath`
// is served by the engine today (server_setup_api.rs). The status and request
// routes are the intake contract this port expects.
std::string StatusPath(const base::DictValue& args);
std::string SubmitPath(const base::DictValue& args);
std::string ConnectedAppsPath(const base::DictValue& args);
// `pages` holds the `{url, title}` entries bound by the browser.
base::DictValue SubmitBody(const base::DictValue& args, base::ListValue pages);
base::DictValue NoteQuizSubmitBody(const base::DictValue& args,
                                   base::DictValue note_quiz);
// `POST …/{setup_id}/finish` for complete. Reconcile is a `GET` on the same
// path with `scope_id`, `request_id` and, when given, `task_id`. The complete
// body is the validated request itself: `scope`, `request_id`, `task_id?`.
std::string FinishPath(std::string_view operation, const base::DictValue& args);

// A receipt the renderer may see: only known fields, for this scope and, when
// given, this request and task.
std::optional<base::DictValue> AdmitReceipt(const base::Value* value,
                                            const base::DictValue& scope,
                                            const std::string* request_id,
                                            const std::string* task_id);

base::DictValue StatusReply(const std::optional<EngineReply>& reply,
                            const base::DictValue& args);
base::DictValue SubmitReply(const std::optional<EngineReply>& reply,
                            const base::DictValue& args);
// The browser refused to bind a page (`page_changed` or `page_denied`). The
// refusal is definite only when the engine fenced this request unadmitted;
// an admitted request returns its receipt. `reply` is a status read.
base::DictValue RefusedSubmitReply(const std::optional<EngineReply>& reply,
                                   const base::DictValue& args,
                                   std::string_view refusal);
base::DictValue ConnectedAppsReply(const std::optional<EngineReply>& reply,
                                   const base::DictValue& args);
// A Finish receipt for exactly this scope, request and task:
// `{..., completed: true, completed_at}`. Reconcile may instead return
// `{..., state: "not_committed"}`; complete reports that as an error.
base::DictValue FinishReply(const std::optional<EngineReply>& reply,
                            std::string_view operation,
                            const base::DictValue& args);
// The task to open when a status read re-admits this exact receipt.
std::optional<GURL> OpenTarget(const std::optional<EngineReply>& reply,
                               const base::DictValue& args);
GURL TaskUrl(std::string_view task_id);

base::DictValue Error(std::string_view code, std::string_view message);

}  // namespace magican::welcome::first_drop

#endif  // CHROME_BROWSER_MAGICAN_WELCOME_WELCOME_FIRST_DROP_H_
