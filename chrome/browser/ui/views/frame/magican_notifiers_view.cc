// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/magican_notifiers_view.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ref.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/thread_binding/page_context_lease.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/views/frame/left_loom_web_view.h"
#include "chrome/common/magican/notifiers.mojom.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/webui_url_constants.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point3_f.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/event_monitor.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/view_targeter.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#endif

namespace magican {

namespace {

constexpr char kNotifiersUrl[] = "chrome-untrusted://magican-app/notifiers";
constexpr int kToolbarGap = 10;
constexpr int kMaxDropdownWidth = 380;
constexpr int kPresentationDotSize = 20;
constexpr int kPresentationDotCorner = 40;
constexpr size_t kMaxRegions = 12;
constexpr int kCoordinateLimit = 32768;
constexpr size_t kMaxAppPathBytes = 4096;
#if BUILDFLAG(IS_MAC)
// A snapshot may last through the next five-second renderer poll and its
// bounded read. A suspended or disconnected renderer cannot leave amber set.
constexpr base::TimeDelta kWorkspaceRunsAttentionLifetime = base::Seconds(12);

struct WorkspaceRunsSnapshot {
  std::string json;
  std::set<std::string> pending_item_ids;
};

bool IsWorkspaceRunsPendingItemId(std::string_view id) {
  return !id.empty() && id.size() <= 128 && id != "." && id != ".." &&
         std::ranges::all_of(id, [](char character) {
           return base::IsAsciiAlphaNumeric(character) || character == '-' ||
                  character == '_' || character == '.' || character == ':';
         });
}
#endif

GURL NotifierDestination(std::string_view path) {
  // The settings footer is one fixed browser action. Other app paths still
  // go through the packaged destination allowlist below.
  if (path == "/settings/this-mac#browser") {
#if BUILDFLAG(IS_MAC)
    return GURL(base::StrCat({chrome::kChromeUIMagicanSettingsURL, "#browser"}));
#else
    return GURL(base::StrCat({chrome::kPackagedMagicanUiOrigin,
                             "/everyday-magic"}));
#endif
  }
  if (path.size() > kMaxAppPathBytes ||
      std::ranges::any_of(path, [](unsigned char c) {
        return c <= ' ' || c == 0x7f || c == '\\';
      })) {
    return GURL();
  }
  const std::string_view route = path.substr(0, path.find_first_of("?#"));
  constexpr std::string_view kDestinations[] = {
      "/attention", "/coding-runs", "/feed", "/home", "/live-work", "/notes",
      "/vibe", "/work",
  };
  if (route == "/chat") {
    constexpr std::string_view kExcerptDraft = "/chat?excerpt_draft=";
    // Admit only the opaque draft handoff. General chat query strings can
    // carry an auto-send or select a different conversation.
    if (!path.starts_with(kExcerptDraft) ||
        !base::Uuid::ParseLowercase(path.substr(kExcerptDraft.size()))
             .is_valid()) {
      return GURL();
    }
  } else if (route == "/lessons") {
    constexpr std::string_view kPlayLesson = "/lessons?play=";
    constexpr size_t kMaxLessonIdChars = 120;
    if (!path.starts_with(kPlayLesson)) {
      return GURL();
    }
    // The scoped Stage package key is the only admitted argument. The engine's
    // form encoder escapes the colon allowed in a package key.
    std::string lesson(path.substr(kPlayLesson.size()));
    base::ReplaceSubstringsAfterOffset(&lesson, 0, "%3A", ":");
    if (lesson.empty() || lesson.size() > kMaxLessonIdChars ||
        lesson == "." || lesson == ".." ||
        !std::ranges::all_of(lesson, [](char c) {
          return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '-' ||
                 c == '.' || c == ':';
        })) {
      return GURL();
    }
  } else if (path != kLeftLoomRunsPath &&
             !std::ranges::contains(kDestinations, route)) {
    return GURL();
  }
  const GURL url(base::StrCat({chrome::kPackagedMagicanUiOrigin, path}));
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == route ? url
                                                                  : GURL();
}

bool IsWorkspaceRunsDestination(std::string_view path) {
  constexpr std::string_view kWorkspaceRunsDestinations[] = {
      "/attention",
      "/live-work",
      kLeftLoomRunsPath,
  };
  return std::ranges::contains(kWorkspaceRunsDestinations, path);
}

class NotifiersContents
    : public content::WebContentsUserData<NotifiersContents> {
 public:
  ~NotifiersContents() override = default;
  const base::WeakPtr<MagicanNotifiersView>& view() const { return view_; }

 private:
  friend content::WebContentsUserData<NotifiersContents>;

  NotifiersContents(content::WebContents* contents,
                    base::WeakPtr<MagicanNotifiersView> view)
      : content::WebContentsUserData<NotifiersContents>(*contents),
        view_(std::move(view)) {}
  const base::WeakPtr<MagicanNotifiersView> view_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(NotifiersContents);

class NotifiersNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit NotifiersNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}
  ~NotifiersNavigationThrottle() override = default;

 private:
  ThrottleCheckResult WillStartRequest() override { return Check(); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return Check(); }
  const char* GetNameForLogging() override {
    return "MagicanNotifiersNavigationThrottle";
  }

  ThrottleCheckResult Check() {
    auto* handle = navigation_handle();
    return handle->IsInPrimaryMainFrame() &&
                   handle->GetURL().GetWithoutRef() == GURL(kNotifiersUrl)
               ? PROCEED
               : CANCEL_AND_IGNORE;
  }
};

#if BUILDFLAG(IS_MAC)
std::string ReadWorkspaceEarHistory(
    scoped_refptr<startup::WorkspaceWindowSession> session) {
  constexpr size_t kMaxEarResponseBytes = 32 * 1024;
  const auto read = [&session](std::string_view path)
      -> std::optional<base::DictValue> {
    auto response = session->Request("GET", path, {});
    if (!response || response->status != 200 ||
        response->body.size() > kMaxEarResponseBytes) {
      return std::nullopt;
    }
    return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
  };

  const auto heard = read("/api/magician/v2/media/voice/saved-tasks");
  // The owner-gated ideas read checks that Everyday Magic is still on.
  // Run it last, and never return the receipts alone if it refuses.
  const auto offered = read("/api/magician/v2/magic/ear/ideas");
  const auto* ideas = offered ? offered->FindList("ideas") : nullptr;
  if (!ideas) {
    return std::string();
  }
  base::DictValue history;
  history.Set("ideas", ideas->Clone());
  if (const auto* receipts = heard ? heard->FindList("receipts") : nullptr) {
    history.Set("receipts", receipts->Clone());
  }
  return base::WriteJson(history).value_or(std::string());
}

constexpr base::TimeDelta kWorkspacePageLeaseDuration = base::Seconds(30);
constexpr size_t kMaxWorkspaceNoteTextBytes = 4000 * 4;

base::DictValue WorkspacePageAddress(const PageContextLease::Address& page) {
  base::DictValue address;
  address.Set("url", page.url);
  if (!page.canonical_url.empty()) {
    address.Set("canonicalUrl", page.canonical_url);
  }
  if (!page.og_url.empty()) {
    address.Set("ogUrl", page.og_url);
  }
  return address;
}

std::optional<base::DictValue> RequestWorkspacePageData(
    const startup::WorkspaceWindowSession& session,
    std::string_view path,
    const base::DictValue& body) {
  auto encoded = base::WriteJson(body);
  if (!encoded) {
    return std::nullopt;
  }
  auto response = session.Request("POST", path, std::move(*encoded));
  constexpr size_t kMaxResponseBytes = 512 * 1024;
  if (!response || response->status != 200 ||
      response->body.size() > kMaxResponseBytes) {
    return std::nullopt;
  }
  return base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
}

base::DictValue ReadWorkspacePageMemoryForAddress(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    PageContextLease::Address page,
    base::TimeTicks expiry,
    scoped_refptr<startup::CustodyLiveness> liveness) {
  return startup::ReadPageMemoryForAddress(
      session->roster(), session.get(), WorkspacePageAddress(page), expiry,
      *liveness, /*include_note_count=*/false);
}

bool SaveWorkspacePageNoteForAddress(
    scoped_refptr<startup::WorkspaceWindowSession> session,
    PageContextLease::Address page,
    const std::string& text,
    const std::string& capture_id) {
  auto result =
      RequestWorkspacePageData(*session, "/api/magician/v2/notes/by-page/add",
                               base::DictValue()
                                   .Set("address", WorkspacePageAddress(page))
                                   .Set("kind", "note")
                                   .Set("text", text)
                                   .Set("captureId", capture_id));
  const auto* note = result ? result->FindDict("note") : nullptr;
  const auto* path = note ? note->FindString("path") : nullptr;
  return path && !path->empty();
}

struct WorkspacePageNoteTarget {
  uint32_t revision;
  base::WeakPtr<content::WebContents> source;
  scoped_refptr<startup::WorkspaceWindowSession> session;
  base::TimeTicks expiry;
  std::unique_ptr<PageContextLease> lease;
  std::string token;
};
#endif

class NotifiersDocument
    : public content::DocumentService<mojom::NotifiersHost> {
 public:
  NotifiersDocument(content::RenderFrameHost& frame,
                    base::WeakPtr<MagicanNotifiersView> view,
                    mojo::PendingReceiver<mojom::NotifiersHost> receiver,
                    base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key),
        view_(std::move(view)) {}

 private:
  ~NotifiersDocument() override {
#if BUILDFLAG(IS_MAC)
    ClearWorkspaceRunsAttention();
#endif
  }

  void Probe(ProbeCallback reply) override {
    std::move(reply).Run(IsCurrent());
  }

  void Subscribe(mojo::PendingRemote<mojom::NotifiersClient> client) override {
    if (!client.is_valid() || !IsCurrent()) {
      return;
    }
    client_.reset();
    client_.Bind(std::move(client));
    geometry_subscription_ = view_->ObserveGeometry(base::BindRepeating(
        &NotifiersDocument::NotifyGeometry, base::Unretained(this)));
    command_subscription_ = view_->ObserveCommands(base::BindRepeating(
        &NotifiersDocument::NotifyCommand, base::Unretained(this)));
    excerpt_save_subscription_ =
        view_->ObserveExcerptSaves(base::BindRepeating(
            &NotifiersDocument::NotifyExcerptSaved, base::Unretained(this)));
    NotifyGeometry();
  }

  void AnimateChipToSheet(
      uint32_t revision,
      mojom::NotifiersSourceRectPtr source) override {
    if (!IsCurrent() || !source) {
      return;
    }
    view_->AnimateChipToSheet(
        render_frame_host(), revision,
        gfx::RectF(source->x, source->y, source->width, source->height));
  }

  void SetHitRegions(uint32_t revision,
                     const std::vector<int32_t>& coordinates,
                     bool sheet_backdrop) override {
    if (!IsCurrent() || coordinates.size() % 4 != 0 ||
        coordinates.size() > 4 * kMaxRegions) {
      return;
    }
    std::vector<gfx::Rect> regions;
    regions.reserve(coordinates.size() / 4);
    for (size_t i = 0; i < coordinates.size(); i += 4) {
      if (coordinates[i] < 0 || coordinates[i] >= kCoordinateLimit ||
          coordinates[i + 1] < 0 || coordinates[i + 1] >= kCoordinateLimit ||
          coordinates[i + 2] <= 0 || coordinates[i + 2] > kMaxDropdownWidth ||
          coordinates[i + 3] <= 0 || coordinates[i + 3] >= kCoordinateLimit) {
        return;
      }
      regions.emplace_back(coordinates[i], coordinates[i + 1],
                           coordinates[i + 2], coordinates[i + 3]);
    }
    view_->SetHitRegions(render_frame_host(), revision, regions,
                         sheet_backdrop);
  }

  void SetRunsAttention(uint32_t revision, bool active) override {
    if (!view_) {
      return;
    }
    if (view_->profile_publishers_allowed()) {
      view_->SetRunsAttention(render_frame_host(), revision, active);
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (auto session = CurrentWorkspaceRunsSnapshot(revision)) {
      view_->SetRunsAttention(render_frame_host(), revision, active,
                              session.get());
    }
#endif
  }

  void OpenReader(uint32_t revision) override {
    if (IsCurrent() && render_frame_host().ConsumeTransientUserActivation()) {
      view_->OpenReader(revision);
    }
  }

  void OpenPageInfo(uint32_t revision) override {
    if (IsCurrent() && render_frame_host().ConsumeTransientUserActivation()) {
      view_->OpenPageInfo(revision);
    }
  }

  void OpenAppPath(uint32_t revision, const std::string& path) override {
    if (IsCurrent()) {
      view_->OpenAppPath(render_frame_host(), revision, path);
    }
  }

  void SetEarLoudness(uint32_t revision,
                      mojom::NotifiersEarLoudness loudness) override {
    if (view_) {
      view_->SetEarLoudness(render_frame_host(), revision, loudness);
    }
  }

  void PauseEar(uint32_t revision) override {
    if (view_) {
      view_->PauseEar(render_frame_host(), revision);
    }
  }

  void ListenToTab(uint32_t revision) override {
    if (view_) {
      view_->ListenToTab(render_frame_host(), revision);
    }
  }

  void ReadPageContext(uint32_t revision,
                       ReadPageContextCallback reply) override {
    auto* source = CurrentPageSource(revision);
    if (!source || !render_frame_host().ConsumeTransientUserActivation()) {
      std::move(reply).Run(nullptr);
      return;
    }
    const uint64_t generation = ++page_generation_;
    page_expiry_timer_.Stop();
    page_lease_.reset();
    page_token_.clear();
    PageContextLease::Capture(
        *source,
        base::BindOnce(&NotifiersDocument::FinishPageContext,
                       weak_factory_.GetWeakPtr(), revision, generation,
                       source->GetWeakPtr(), std::move(reply)));
  }

  void ValidatePageContext(uint32_t revision,
                           const std::string& token,
                           ValidatePageContextCallback reply) override {
    if (token.size() != 32 || token != page_token_) {
      std::move(reply).Run(false);
      return;
    }
    const bool current = base::TimeTicks::Now() < page_expiry_ &&
                         page_source_ &&
                         CurrentPageSource(revision) == page_source_.get() &&
                         page_revision_ == revision && page_lease_ &&
                         page_lease_->ReadCurrent().has_value();
    if (!current) {
      page_lease_.reset();
      page_token_.clear();
    }
    std::move(reply).Run(current);
  }

  void ReadWorkspaceRuns(uint32_t revision,
                         ReadWorkspaceRunsCallback reply) override {
#if BUILDFLAG(IS_MAC)
    auto session = CurrentRunsSession(revision);
    if (!session) {
      if (workspace_runs_attention_revision_ == revision) {
        ClearWorkspaceRunsAttention();
      }
      std::move(reply).Run(std::string());
      return;
    }
    if (runs_read_pending_ || base::TimeTicks::Now() < next_runs_read_) {
      std::move(reply).Run(std::string());
      return;
    }
    runs_read_pending_ = true;
    next_runs_read_ = base::TimeTicks::Now() + base::Seconds(2);
    auto [posted, rejected] = base::SplitOnceCallback(std::move(reply));
    if (base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(
                [](scoped_refptr<startup::WorkspaceWindowSession> session) {
                  auto response =
                      session->Request("GET",
                                       "/api/magician/v2/work/live?circle=true",
                                       {});
                  if (!response || response->status != 200 ||
                      response->body.size() > 512 * 1024) {
                    return WorkspaceRunsSnapshot();
                  }
                  const auto snapshot = base::JSONReader::ReadDict(
                      response->body, base::JSON_PARSE_RFC);
                  const auto* items =
                      snapshot ? snapshot->FindList("items") : nullptr;
                  if (!items) {
                    return WorkspaceRunsSnapshot();
                  }
                  WorkspaceRunsSnapshot result;
                  result.json = std::move(response->body);
                  for (const auto& item : *items) {
                    const auto* row = item.GetIfDict();
                    const auto* state =
                        row ? row->FindString("state") : nullptr;
                    if (!state ||
                        (*state != "needs_you" && *state != "paused")) {
                      continue;
                    }
                    const auto* id = row->FindString("pending_item_id");
                    if (!id || !IsWorkspaceRunsPendingItemId(*id)) {
                      const auto* action = row->FindDict("action");
                      const auto* kind =
                          action ? action->FindString("kind") : nullptr;
                      id =
                          kind && (*kind == "answer" || *kind == "approve_diff")
                              ? action->FindString("id")
                              : nullptr;
                    }
                    if (id && IsWorkspaceRunsPendingItemId(*id)) {
                      result.pending_item_ids.insert(*id);
                    }
                  }
                  return result;
                },
                session),
            base::BindOnce(&NotifiersDocument::FinishWorkspaceRuns,
                           weak_factory_.GetWeakPtr(), revision, session,
                           std::move(posted)))) {
      return;
    }
    runs_read_pending_ = false;
    std::move(rejected).Run(std::string());
#else
    std::move(reply).Run(std::string());
#endif
  }

  void ReadWorkspaceRunsQuestion(
      uint32_t revision,
      const std::string& item_id,
      ReadWorkspaceRunsQuestionCallback reply) override {
#if BUILDFLAG(IS_MAC)
    auto session = CurrentWorkspaceRunsSnapshot(revision);
    if (!session || !IsWorkspaceRunsPendingItemId(item_id) ||
        !workspace_runs_pending_items_.contains(item_id) ||
        runs_question_read_pending_ ||
        base::TimeTicks::Now() < next_runs_question_read_) {
      std::move(reply).Run(std::string());
      return;
    }
    runs_question_read_pending_ = true;
    next_runs_question_read_ = base::TimeTicks::Now() + base::Seconds(2);
    auto [posted, rejected] = base::SplitOnceCallback(std::move(reply));
    if (base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(
                [](scoped_refptr<startup::WorkspaceWindowSession> session,
                   const std::string& item_id) {
                  auto response = session->Request(
                      "GET",
                      base::StrCat(
                          {"/api/magician/v2/feed/attention/", item_id}),
                      {});
                  if (!response || response->status != 200 ||
                      response->body.size() > 64 * 1024 ||
                      !base::JSONReader::ReadDict(response->body,
                                                  base::JSON_PARSE_RFC)) {
                    return std::string();
                  }
                  return std::move(response->body);
                },
                session, item_id),
            base::BindOnce(&NotifiersDocument::FinishWorkspaceRunsQuestion,
                           weak_factory_.GetWeakPtr(), revision, session,
                           item_id, std::move(posted)))) {
      return;
    }
    runs_question_read_pending_ = false;
    std::move(rejected).Run(std::string());
#else
    std::move(reply).Run(std::string());
#endif
  }

  void ReadWorkspacePageMemory(uint32_t revision,
                               ReadWorkspacePageMemoryCallback reply) override {
#if BUILDFLAG(IS_MAC)
    auto session = CurrentWorkspacePageSession(revision);
    if (!session || workspace_page_memory_pending_ ||
        !render_frame_host().ConsumeTransientUserActivation()) {
      std::move(reply).Run(std::string());
      return;
    }
    auto* source = view_->PageContextSource();
    if (!source) {
      std::move(reply).Run(std::string());
      return;
    }
    workspace_page_note_expiry_.Stop();
    workspace_page_note_target_.reset();
    workspace_page_memory_pending_ = true;
    PageContextLease::Capture(
        *source,
        base::BindOnce(&NotifiersDocument::ReadCapturedWorkspacePage,
                       weak_factory_.GetWeakPtr(), revision,
                       source->GetWeakPtr(), session,
                       base::TimeTicks::Now() + kWorkspacePageLeaseDuration,
                       std::move(reply)));
#else
    std::move(reply).Run(std::string());
#endif
  }

  void ReadWorkspaceEar(uint32_t revision,
                        ReadWorkspaceEarCallback reply) override {
#if BUILDFLAG(IS_MAC)
    auto session = CurrentWorkspacePageSession(revision);
    auto* source = session ? view_->PageContextSource() : nullptr;
    if (!source || workspace_ear_pending_ ||
        !render_frame_host().ConsumeTransientUserActivation()) {
      std::move(reply).Run(std::string());
      return;
    }
    workspace_ear_pending_ = true;
    auto [posted, rejected] = base::SplitOnceCallback(std::move(reply));
    if (base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(&ReadWorkspaceEarHistory, session),
            base::BindOnce(&NotifiersDocument::FinishWorkspaceEar,
                           weak_factory_.GetWeakPtr(), revision,
                           source->GetWeakPtr(), session,
                           base::TimeTicks::Now() + base::Seconds(8),
                           std::move(posted)))) {
      return;
    }
    workspace_ear_pending_ = false;
    std::move(rejected).Run(std::string());
#else
    std::move(reply).Run(std::string());
#endif
  }

  void SaveWorkspacePageNote(uint32_t revision,
                             const std::string& token,
                             const std::string& text,
                             const std::string& capture_id,
                             SaveWorkspacePageNoteCallback reply) override {
#if BUILDFLAG(IS_MAC)
    if (workspace_page_note_pending_ || text.empty() ||
        text.size() > kMaxWorkspaceNoteTextBytes || !base::IsStringUTF8(text) ||
        capture_id.size() != 32 ||
        !base::ContainsOnlyChars(capture_id, "0123456789abcdef")) {
      std::move(reply).Run(false);
      return;
    }
    auto address = CurrentWorkspaceNoteAddress(revision, token);
    if (!address || !render_frame_host().ConsumeTransientUserActivation()) {
      std::move(reply).Run(false);
      return;
    }
    // Retries from the same draft keep the same capture ID. The workspace
    // Notes writer checks that the ID did not name a different entry.
    workspace_page_note_pending_ = true;
    auto [posted, rejected] = base::SplitOnceCallback(std::move(reply));
    if (base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(&SaveWorkspacePageNoteForAddress,
                           workspace_page_note_target_->session,
                           std::move(*address), text, capture_id),
            base::BindOnce(&NotifiersDocument::FinishWorkspacePageNote,
                           weak_factory_.GetWeakPtr(), revision, token,
                           std::move(posted)))) {
      return;
    }
    workspace_page_note_pending_ = false;
    std::move(rejected).Run(false);
#else
    std::move(reply).Run(false);
#endif
  }

#if BUILDFLAG(IS_MAC)
  void FinishWorkspaceEar(
      uint32_t revision,
      base::WeakPtr<content::WebContents> source,
      scoped_refptr<startup::WorkspaceWindowSession> session,
      base::TimeTicks deadline,
      ReadWorkspaceEarCallback reply,
      std::string json) {
    workspace_ear_pending_ = false;
    if (!source || base::TimeTicks::Now() >= deadline ||
        CurrentWorkspacePageSession(revision) != session ||
        view_->PageContextSource() != source.get()) {
      json.clear();
    }
    std::move(reply).Run(std::move(json));
  }

  std::optional<PageContextLease::Address> CurrentWorkspaceNoteAddress(
      uint32_t revision,
      const std::string& token) {
    if (!workspace_page_note_target_) {
      return std::nullopt;
    }
    const auto& target = *workspace_page_note_target_;
    if (token != target.token || revision != target.revision ||
        base::TimeTicks::Now() >= target.expiry || !target.source ||
        CurrentWorkspacePageSession(revision) != target.session ||
        view_->PageContextSource() != target.source.get()) {
      return std::nullopt;
    }
    return target.lease->ReadCurrent();
  }

  void FinishWorkspacePageNote(uint32_t revision,
                               const std::string& token,
                               SaveWorkspacePageNoteCallback reply,
                               bool saved) {
    workspace_page_note_pending_ = false;
    std::move(reply).Run(
        saved && CurrentWorkspaceNoteAddress(revision, token).has_value());
  }

  scoped_refptr<startup::WorkspaceWindowSession> CurrentWorkspacePageSession(
      uint32_t revision) {
    if (!IsCurrent() || view_->profile_publishers_allowed() ||
        !view_->IsDrawn()) {
      return nullptr;
    }
    return CurrentRunsSession(revision);
  }

  void ReadCapturedWorkspacePage(
      uint32_t revision,
      base::WeakPtr<content::WebContents> source,
      scoped_refptr<startup::WorkspaceWindowSession> session,
      base::TimeTicks expiry,
      ReadWorkspacePageMemoryCallback reply,
      std::unique_ptr<PageContextLease> lease) {
    auto address = lease ? lease->ReadCurrent() : std::nullopt;
    if (!address || !source || base::TimeTicks::Now() >= expiry ||
        CurrentWorkspacePageSession(revision) != session ||
        view_->PageContextSource() != source.get()) {
      workspace_page_memory_pending_ = false;
      std::move(reply).Run(std::string());
      return;
    }
    auto liveness =
        base::MakeRefCounted<startup::CustodyLiveness>(std::in_place, true);
    lease->SetRetiredCallback(base::BindRepeating(
        [](scoped_refptr<startup::CustodyLiveness> liveness) {
          liveness->data.store(false);
        },
        liveness));
    auto [posted, rejected] = base::SplitOnceCallback(std::move(reply));
    if (base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
            base::BindOnce(&ReadWorkspacePageMemoryForAddress, session,
                           std::move(*address), expiry, std::move(liveness)),
            base::BindOnce(&NotifiersDocument::FinishWorkspacePageMemory,
                           weak_factory_.GetWeakPtr(), revision, source,
                           session, expiry, std::move(lease),
                           std::move(posted)))) {
      return;
    }
    workspace_page_memory_pending_ = false;
    std::move(rejected).Run(std::string());
  }

  void FinishWorkspacePageMemory(
      uint32_t revision,
      base::WeakPtr<content::WebContents> source,
      scoped_refptr<startup::WorkspaceWindowSession> session,
      base::TimeTicks expiry,
      std::unique_ptr<PageContextLease> lease,
      ReadWorkspacePageMemoryCallback reply,
      base::DictValue projection) {
    workspace_page_memory_pending_ = false;
    const auto remaining = expiry - base::TimeTicks::Now();
    if (projection.empty() || !source || !remaining.is_positive() ||
        CurrentWorkspacePageSession(revision) != session ||
        view_->PageContextSource() != source.get() || !lease->ReadCurrent()) {
      std::move(reply).Run(std::string());
      return;
    }
    auto token = base::UnguessableToken::Create().ToString();
    projection.Set("noteLease", token);
    auto json = base::WriteJson(projection);
    if (!json) {
      std::move(reply).Run(std::string());
      return;
    }
    workspace_page_note_target_.emplace(WorkspacePageNoteTarget{
        revision, source, session, expiry, std::move(lease), std::move(token)});
    workspace_page_note_expiry_.Start(
        FROM_HERE, remaining,
        base::BindOnce(&NotifiersDocument::ExpireWorkspacePageNote,
                       weak_factory_.GetWeakPtr()));
    std::move(reply).Run(std::move(*json));
  }

  void ExpireWorkspacePageNote() { workspace_page_note_target_.reset(); }

  scoped_refptr<startup::WorkspaceWindowSession> CurrentRunsSession(
      uint32_t revision) {
    if (!IsCurrent() || revision != view_->revision() ||
        view_->GetGeometry()->presentation) {
      return nullptr;
    }
    // A bound overlay may have no hit regions until its first snapshot.
    // PageContextSource checks that the owning window is still active.
    auto* tab = view_->PageContextSource();
    auto* collection = GlobalBrowserCollection::GetInstance();
    auto* window =
        tab && collection ? collection->FindBrowserWithTab(tab) : nullptr;
    if (!window ||
        tab->GetBrowserContext() != render_frame_host().GetBrowserContext()) {
      return nullptr;
    }
    return startup::WorkspaceSessionForWindow(*window);
  }

  scoped_refptr<startup::WorkspaceWindowSession> CurrentWorkspaceRunsSnapshot(
      uint32_t revision) {
    if (workspace_runs_attention_revision_ != revision ||
        !workspace_runs_attention_session_ ||
        CurrentRunsSession(revision) != workspace_runs_attention_session_ ||
        view_->profile_publishers_allowed()) {
      return nullptr;
    }
    return workspace_runs_attention_session_;
  }

  void FinishWorkspaceRuns(
      uint32_t revision,
      scoped_refptr<startup::WorkspaceWindowSession> session,
      ReadWorkspaceRunsCallback reply,
      WorkspaceRunsSnapshot snapshot) {
    runs_read_pending_ = false;
    if (CurrentRunsSession(revision) != session) {
      snapshot.json.clear();
    }
    if (snapshot.json.empty()) {
      ClearWorkspaceRunsAttention();
    } else if (!view_->profile_publishers_allowed()) {
      workspace_runs_attention_revision_ = revision;
      workspace_runs_attention_session_ = std::move(session);
      workspace_runs_pending_items_ = std::move(snapshot.pending_item_ids);
      workspace_runs_attention_timer_.Start(
          FROM_HERE, kWorkspaceRunsAttentionLifetime,
          base::BindOnce(&NotifiersDocument::ClearWorkspaceRunsAttention,
                         weak_factory_.GetWeakPtr()));
    }
    std::move(reply).Run(std::move(snapshot.json));
  }

  void FinishWorkspaceRunsQuestion(
      uint32_t revision,
      scoped_refptr<startup::WorkspaceWindowSession> session,
      const std::string& item_id,
      ReadWorkspaceRunsQuestionCallback reply,
      std::string json) {
    runs_question_read_pending_ = false;
    if (CurrentWorkspaceRunsSnapshot(revision) != session ||
        !workspace_runs_pending_items_.contains(item_id)) {
      json.clear();
    }
    std::move(reply).Run(std::move(json));
  }

  void ClearWorkspaceRunsAttention() {
    workspace_runs_pending_items_.clear();
    auto session = std::move(workspace_runs_attention_session_);
    workspace_runs_attention_timer_.Stop();
    const auto revision =
        std::exchange(workspace_runs_attention_revision_, std::nullopt);
    if (view_ && revision && session) {
      view_->SetRunsAttention(render_frame_host(), *revision, false,
                              session.get());
    }
  }
#endif

  content::WebContents* CurrentPageSource(uint32_t revision) {
    if (!IsCurrent() || !view_->profile_publishers_allowed() ||
        revision != view_->revision() || view_->GetGeometry()->presentation ||
        !view_->IsDrawn()) {
      return nullptr;
    }
    return view_->PageContextSource();
  }

  void FinishPageContext(uint32_t revision,
                         uint64_t generation,
                         base::WeakPtr<content::WebContents> source,
                         ReadPageContextCallback reply,
                         std::unique_ptr<PageContextLease> lease) {
    const auto address = lease ? lease->ReadCurrent() : std::nullopt;
    if (generation != page_generation_ || !source ||
        CurrentPageSource(revision) != source.get() || !address) {
      std::move(reply).Run(nullptr);
      return;
    }
    page_lease_ = std::move(lease);
    page_lease_->SetRetiredCallback(
        base::BindRepeating(&NotifiersDocument::OnPageLeaseRetired,
                            weak_factory_.GetWeakPtr(), generation));
    page_source_ = source;
    page_revision_ = revision;
    page_expiry_ = base::TimeTicks::Now() + base::Seconds(30);
    page_token_ = base::UnguessableToken::Create().ToString();
    page_expiry_timer_.Start(
        FROM_HERE, base::Seconds(30),
        base::BindOnce(&NotifiersDocument::ExpirePageContext,
                       weak_factory_.GetWeakPtr(), generation));
    std::move(reply).Run(mojom::NotifiersPageContext::New(
        revision, page_token_, address->url, address->canonical_url,
        address->og_url));
  }

  void ExpirePageContext(uint64_t generation) {
    if (generation == page_generation_) {
      page_lease_.reset();
      page_token_.clear();
    }
  }

  void OnPageLeaseRetired(uint64_t generation) {
    if (generation == page_generation_ && view_) {
      page_token_.clear();
      // Notify the document so a scoped request can abort when No AI changes,
      // as well as when the active tab or document changes.
      view_->InvalidatePage();
    }
  }

  bool IsCurrent() { return view_ && view_->CanBind(render_frame_host()); }

  void NotifyGeometry() {
    if (client_.is_bound() && IsCurrent()) {
      auto geometry = view_->GetGeometry();
#if BUILDFLAG(IS_MAC)
      geometry->workspace_ear_available =
          !geometry->profile_publishers_allowed &&
          CurrentRunsSession(geometry->revision) != nullptr;
#endif
      client_->OnGeometry(std::move(geometry));
    }
  }

  void NotifyCommand(mojom::NotifiersCommand command,
                     int anchor_x,
                     uint32_t revision,
                     const std::string& pending_item_id) {
    if (client_.is_bound() && IsCurrent()) {
      client_->OnCommand(command, anchor_x, revision, pending_item_id);
    }
  }

  void NotifyExcerptSaved(const std::string& excerpt_id,
                          int32_t source_tab,
                          uint32_t revision,
                          const std::optional<gfx::Point>& origin,
                          bool require_scoped_drop) {
    if (client_.is_bound() && IsCurrent()) {
      client_->OnExcerptSaved(
          excerpt_id, source_tab, revision,
          origin ? mojom::NotifiersExcerptOrigin::New(origin->x(), origin->y())
                 : nullptr,
          require_scoped_drop);
    }
  }

  const base::WeakPtr<MagicanNotifiersView> view_;
  mojo::Remote<mojom::NotifiersClient> client_;
  base::CallbackListSubscription geometry_subscription_;
  base::CallbackListSubscription command_subscription_;
  base::CallbackListSubscription excerpt_save_subscription_;
  std::unique_ptr<PageContextLease> page_lease_;
  base::WeakPtr<content::WebContents> page_source_;
  uint32_t page_revision_ = 0;
  uint64_t page_generation_ = 0;
  base::TimeTicks page_expiry_;
  base::OneShotTimer page_expiry_timer_;
  std::string page_token_;
#if BUILDFLAG(IS_MAC)
  bool runs_read_pending_ = false;
  bool runs_question_read_pending_ = false;
  bool workspace_page_memory_pending_ = false;
  bool workspace_ear_pending_ = false;
  bool workspace_page_note_pending_ = false;
  std::optional<WorkspacePageNoteTarget> workspace_page_note_target_;
  base::OneShotTimer workspace_page_note_expiry_;
  base::TimeTicks next_runs_read_;
  base::TimeTicks next_runs_question_read_;
  std::set<std::string> workspace_runs_pending_items_;
  std::optional<uint32_t> workspace_runs_attention_revision_;
  scoped_refptr<startup::WorkspaceWindowSession>
      workspace_runs_attention_session_;
  base::OneShotTimer workspace_runs_attention_timer_;
#endif
  base::WeakPtrFactory<NotifiersDocument> weak_factory_{this};
};

}  // namespace

void MaybeAddNotifiersNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (NotifiersContents::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(
        std::make_unique<NotifiersNavigationThrottle>(registry));
  }
}

void BindNotifiers(content::RenderFrameHost* frame,
                   mojo::PendingReceiver<mojom::NotifiersHost> receiver) {
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  auto* tag = contents ? NotifiersContents::FromWebContents(contents) : nullptr;
  if (tag && tag->view() && tag->view()->CanBind(*frame)) {
    base::MakeSelfDeleting<NotifiersDocument>(*frame, tag->view(),
                                              std::move(receiver));
  }
}

class MagicanNotifiersView::PointerMonitor final : public ui::EventObserver {
 public:
  explicit PointerMonitor(MagicanNotifiersView& view)
      : view_(view),
        monitor_(views::EventMonitor::CreateWindowMonitor(
            this,
            view.GetWidget()->GetNativeWindow(),
            {ui::EventType::kMousePressed})) {}
  ~PointerMonitor() override = default;

 private:
  void OnEvent(const ui::Event& event) override {
    if (event.type() == ui::EventType::kMousePressed && monitor_) {
      view_->OnMousePressAt(views::View::ConvertPointFromScreen(
          &*view_, monitor_->GetLastMouseLocation()));
    }
  }

  const raw_ref<MagicanNotifiersView> view_;
  std::unique_ptr<views::EventMonitor> monitor_;
};

MagicanNotifiersView::MagicanNotifiersView(
    content::BrowserContext* context,
    bool profile_publishers_allowed)
    : views::WebView(context),
      profile_publishers_allowed_(profile_publishers_allowed) {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);
  SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
}

MagicanNotifiersView::~MagicanNotifiersView() = default;

void MagicanNotifiersView::AddedToWidget() {
  views::WebView::AddedToWidget();
  pointer_monitor_ = std::make_unique<PointerMonitor>(*this);
}

void MagicanNotifiersView::RemovedFromWidget() {
  CancelChipToSheetAnimation();
  pointer_monitor_.reset();
  views::WebView::RemovedFromWidget();
}

void MagicanNotifiersView::OnMousePressAt(const gfx::Point& local) {
  if ((IsDrawn() || focus_on_report_) && !HitTestPoint(local)) {
    // The window monitor observes before dispatch and cannot consume the
    // press. In particular, do not restore focus before the page gets it.
    DismissWithoutRestoringFocus();
  }
}

void MagicanNotifiersView::DismissWithoutRestoringFocus() {
  return_focus_.SetView(nullptr);
  focus_on_report_ = false;
  SendCommand(mojom::NotifiersCommand::kDismiss);
}

void MagicanNotifiersView::Load(
    [[maybe_unused]] BrowserWindowInterface* browser) {
  const GURL url(kNotifiersUrl);
  auto* contents = GetWebContents(url);
  NotifiersContents::CreateForWebContents(contents, weak_factory_.GetWeakPtr());
#if BUILDFLAG(IS_MAC)
  if (browser) {
    startup::RegisterWorkspaceHostedView(*contents, *browser);
  }
#endif
  contents->SetPageBaseBackgroundColor(SK_ColorTRANSPARENT);
  LoadInitialURL(url);
}

void MagicanNotifiersView::SetPageArea(const gfx::Rect& page_area,
                                       int window_height,
                                       bool presentation) {
  // The region spans the page so the same WebView can also anchor This page
  // under the address bar. The sheet backdrop may cover the page area,
  // while the dropdown remains capped independently.
  gfx::Rect next = page_area;
  next.Inset(gfx::Insets::TLBR(std::min(kToolbarGap, next.height()), 0, 0, 0));
  const int dropdown_cap = window_height * 7 / 10;
  const int dropdown_height = std::min(next.height(), dropdown_cap);
  if (bounds() == next && presentation_ == presentation &&
      max_dropdown_height_ == dropdown_height) {
    return;
  }
  CancelChipToSheetAnimation();
  if (presentation && !presentation_) {
    DismissWithoutRestoringFocus();
  }
  presentation_ = presentation;
  max_dropdown_height_ = dropdown_height;
  SetBoundsRect(next);
  ResetHitRegions();
}

void MagicanNotifiersView::SetOpenReaderCallback(
    base::RepeatingCallback<bool()> callback) {
  open_reader_ = std::move(callback);
}

void MagicanNotifiersView::OpenReader(uint32_t revision) {
  OpenPageUtility(revision, open_reader_);
}

void MagicanNotifiersView::SetOpenPageInfoCallback(
    base::RepeatingCallback<bool()> callback) {
  open_page_info_ = std::move(callback);
}

void MagicanNotifiersView::OpenPageInfo(uint32_t revision) {
  OpenPageUtility(revision, open_page_info_);
}

void MagicanNotifiersView::SetPageContextSourceCallback(
    base::RepeatingCallback<content::WebContents*()> callback) {
  page_context_source_ = std::move(callback);
}

content::WebContents* MagicanNotifiersView::PageContextSource() const {
  return page_context_source_ ? page_context_source_.Run() : nullptr;
}

void MagicanNotifiersView::SetOpenAppPathCallback(
    base::RepeatingCallback<bool(const GURL&)> callback) {
  open_app_path_ = std::move(callback);
}

void MagicanNotifiersView::OpenAppPath(content::RenderFrameHost& frame,
                                       uint32_t revision,
                                       std::string_view path) {
  const bool ear_settings = path == "/settings/this-mac#browser";
  const bool runs_fallback =
      path == "/live-work" && runs_fallback_revision_ &&
      *runs_fallback_revision_ == revision_ && revision == revision_;
  const bool workspace_runs_destination =
      !profile_publishers_allowed_ && IsWorkspaceRunsDestination(path);
  if (runs_fallback) {
    runs_fallback_revision_.reset();
  }
  if ((!profile_publishers_allowed() && !ear_settings &&
       !workspace_runs_destination) ||
      !CanBind(frame) || revision != revision_ || presentation_ ||
      (!IsDrawn() && !runs_fallback) || !open_app_path_) {
    return;
  }
  const GURL destination = NotifierDestination(path);
  if (destination.is_valid() &&
      (runs_fallback || frame.ConsumeTransientUserActivation()) &&
      open_app_path_.Run(destination)) {
    DismissWithoutRestoringFocus();
  }
}

void MagicanNotifiersView::OpenPageUtility(
    uint32_t revision,
    const base::RepeatingCallback<bool()>& open) {
  if (revision == revision_ && !presentation_ && IsDrawn() && open &&
      open.Run()) {
    DismissWithoutRestoringFocus();
  }
}

void MagicanNotifiersView::InvalidatePage() {
  ResetHitRegions();
}

void MagicanNotifiersView::SetStartupPublishersSuspended(bool suspended) {
  const bool was_allowed = profile_publishers_allowed();
  startup_publishers_suspended_ = suspended;
  if (suspended) {
    displayed_run_id_.clear();
  }
  if (was_allowed == profile_publishers_allowed()) {
    return;
  }
  DismissWithoutRestoringFocus();
  ResetHitRegions();
}

void MagicanNotifiersView::SetStartupPeerExpected(bool expected) {
  if (startup_peer_expected_ == expected) {
    return;
  }
  startup_peer_expected_ = expected;
  DismissWithoutRestoringFocus();
  ResetHitRegions();
}

void MagicanNotifiersView::SetDisplayedRunId(const std::string& id) {
  if (displayed_run_id_ != id) {
    displayed_run_id_ = id;
    geometry_observers_.Notify();
  }
}

void MagicanNotifiersView::SetEarListening(
    bool listening, mojom::NotifiersEarLoudness loudness) {
  if (ear_listening_ != listening || ear_loudness_ != loudness) {
    ear_listening_ = listening;
    ear_loudness_ = loudness;
    geometry_observers_.Notify();
  }
}

void MagicanNotifiersView::SetEarCaptureState(
    mojom::NotifiersCaptureState state) {
  if (capture_state_ != state) {
    capture_state_ = state;
    geometry_observers_.Notify();
  }
}

void MagicanNotifiersView::SetEarControls(
    base::RepeatingCallback<void(mojom::NotifiersEarLoudness)> set_loudness,
    base::RepeatingClosure pause) {
  set_ear_loudness_ = std::move(set_loudness);
  pause_ear_ = std::move(pause);
}

bool MagicanNotifiersView::CanControlEar(const content::RenderFrameHost& frame,
                                        uint32_t revision) const {
  return CanBind(frame) && revision == revision_ && ear_listening_ &&
         !presentation_ && IsDrawn();
}

void MagicanNotifiersView::SetEarLoudness(
    content::RenderFrameHost& frame,
    uint32_t revision,
    mojom::NotifiersEarLoudness loudness) {
  if (CanControlEar(frame, revision) && set_ear_loudness_ &&
      frame.ConsumeTransientUserActivation()) {
    set_ear_loudness_.Run(loudness);
  }
}

void MagicanNotifiersView::PauseEar(content::RenderFrameHost& frame,
                                    uint32_t revision) {
  if (CanControlEar(frame, revision) && pause_ear_ &&
      frame.ConsumeTransientUserActivation()) {
    pause_ear_.Run();
  }
}

void MagicanNotifiersView::SetListenToTabCallback(
    base::RepeatingClosure listen_to_tab) {
  listen_to_tab_ = std::move(listen_to_tab);
}

void MagicanNotifiersView::ListenToTab(content::RenderFrameHost& frame,
                                       uint32_t revision) {
  // Deliberately not gated on ear_listening_: starting capture is the action
  // an idle or paused Ear takes. Still requires the current bound document
  // and a fresh user gesture.
  if (CanBind(frame) && revision == revision_ && !presentation_ && IsDrawn() &&
      listen_to_tab_ && frame.ConsumeTransientUserActivation()) {
    listen_to_tab_.Run();
  }
}

void MagicanNotifiersView::SetEarAvailable(bool available) {
  if (ear_available_ != available) {
    ear_available_ = available;
    geometry_observers_.Notify();
  }
}

mojom::NotifiersGeometryPtr MagicanNotifiersView::GetGeometry() const {
  std::optional<std::string> current_run_id;
  if (profile_publishers_allowed() && !presentation_ &&
      !displayed_run_id_.empty()) {
    current_run_id = displayed_run_id_;
  }
  return mojom::NotifiersGeometry::New(
      revision_, width(), height(), max_dropdown_height_, presentation_,
      ear_listening_, ear_loudness_, profile_publishers_allowed(),
      capture_state_, startup_peer_expected_, /*workspace_ear_available=*/false,
      std::move(current_run_id), ear_available_);
}

base::CallbackListSubscription MagicanNotifiersView::ObserveGeometry(
    base::RepeatingClosure cb) {
  return geometry_observers_.Add(std::move(cb));
}

base::CallbackListSubscription MagicanNotifiersView::ObserveCommands(
    CommandCallback cb) {
  return command_observers_.Add(std::move(cb));
}

bool MagicanNotifiersView::SendCommand(mojom::NotifiersCommand command,
                                       int anchor_x,
                                       const std::string& pending_item_id) {
  if (command_observers_.empty() || presentation_ || pending_navigation_ ||
      bounds().IsEmpty()) {
    return false;
  }
  if (command == mojom::NotifiersCommand::kOpenRunsItem &&
      (!profile_publishers_allowed() || pending_item_id.empty() ||
       pending_item_id.size() > 128 ||
       !base::ContainsOnlyChars(
           pending_item_id,
           "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._:-"))) {
    return false;
  }
  focus_on_report_ = command != mojom::NotifiersCommand::kDismiss;
  if (command == mojom::NotifiersCommand::kOpenRuns) {
    runs_fallback_revision_ = revision_;
  } else if (command == mojom::NotifiersCommand::kDismiss) {
    runs_fallback_revision_.reset();
  }
  if (focus_on_report_ && GetFocusManager()) {
    auto* focused = GetFocusManager()->GetFocusedView();
    if (!focused || !Contains(focused)) {
      return_focus_.SetView(focused);
    }
  }
  command_observers_.Notify(command, std::clamp(anchor_x, 0, width()),
                            revision_, pending_item_id);
  if (!focus_on_report_ && return_focus_.view()) {
    return_focus_.view()->RequestFocus();
    return_focus_.SetView(nullptr);
  }
  return true;
}

base::CallbackListSubscription MagicanNotifiersView::ObserveExcerptSaves(
    base::RepeatingCallback<void(const std::string&, int32_t, uint32_t,
                                 const std::optional<gfx::Point>&, bool)> cb) {
  return excerpt_save_observers_.Add(std::move(cb));
}

void MagicanNotifiersView::NotifyExcerptSaved(
    const std::string& excerpt_id,
    int32_t source_tab,
    const std::optional<gfx::Rect>& selection_screen_bounds,
    bool require_scoped_drop) {
  // An empty strip has no hit regions and is hidden until the first receipt.
  // The owner widget and parent still have to be visible.
  if (!GetWidget() || !GetWidget()->IsVisible() || !parent() ||
      !parent()->IsDrawn() || pending_navigation_ || bounds().IsEmpty() ||
      presentation_ || !profile_publishers_allowed() ||
      excerpt_save_observers_.empty() ||
      std::ranges::find(recent_excerpt_saves_, excerpt_id) !=
          recent_excerpt_saves_.end()) {
    return;
  }
  constexpr size_t kMaxRecentExcerptSaves = 32;
  if (recent_excerpt_saves_.size() >= kMaxRecentExcerptSaves) {
    recent_excerpt_saves_.pop_front();
  }
  recent_excerpt_saves_.push_back(excerpt_id);
  std::optional<gfx::Point> origin;
  if (selection_screen_bounds) {
    const gfx::Point point = views::View::ConvertPointFromScreen(
        this, selection_screen_bounds->CenterPoint());
    // An off-viewport source still gets the confirmation. Clamping it would
    // turn it into a different source for the animation.
    if (GetLocalBounds().Contains(point) && point.x() < kCoordinateLimit &&
        point.y() < kCoordinateLimit) {
      origin = point;
    }
  }
  excerpt_save_observers_.Notify(excerpt_id, source_tab, revision_, origin,
                                 require_scoped_drop);
}

bool MagicanNotifiersView::CanBind(
    const content::RenderFrameHost& frame) const {
  return !pending_navigation_ && web_contents() &&
         NotifiersContents::FromWebContents(web_contents()) &&
         &frame == web_contents()->GetPrimaryMainFrame() && frame.IsActive() &&
         !frame.IsErrorDocument() && !frame.GetParentOrOuterDocument() &&
         frame.GetLastCommittedURL().GetWithoutRef() == GURL(kNotifiersUrl);
}

void MagicanNotifiersView::SetRunsAttentionCallback(
    RunsAttentionCallback callback) {
  runs_attention_ = std::move(callback);
}

bool MagicanNotifiersView::SetRunsAttention(
    const content::RenderFrameHost& frame,
    uint32_t revision,
    bool active,
    const startup::WorkspaceWindowSession* workspace_session) {
  const bool profile_source = !workspace_session;
  if (!runs_attention_ || revision != revision_ || !CanBind(frame) ||
      profile_source != profile_publishers_allowed() || presentation_ ||
      bounds().IsEmpty()) {
    return false;
  }
  runs_attention_.Run(active, workspace_session);
  return true;
}

bool MagicanNotifiersView::SetHitRegions(const content::RenderFrameHost& frame,
                                         uint32_t revision,
                                         base::span<const gfx::Rect> regions,
                                         bool sheet_backdrop) {
  if (!CanBind(frame) || revision != revision_ ||
      regions.size() > (presentation_ ? 1u : kMaxRegions)) {
    return false;
  }
  std::vector<gfx::Rect> clipped;
  clipped.reserve(regions.size());
  for (const gfx::Rect& region : regions) {
    if (region.IsEmpty() || region.x() < 0 || region.y() < 0 ||
        region.x() >= kCoordinateLimit || region.y() >= kCoordinateLimit ||
        region.width() > kMaxDropdownWidth ||
        region.height() >= kCoordinateLimit) {
      return false;
    }
    if (presentation_ && (region.width() > kPresentationDotSize ||
                          region.height() > kPresentationDotSize ||
                          region.x() < width() - kPresentationDotCorner ||
                          region.y() >= kPresentationDotCorner)) {
      return false;
    }
    gfx::Rect visible = region;
    visible.Intersect(GetLocalBounds());
    if (!visible.IsEmpty()) {
      clipped.push_back(visible);
    }
  }
  hit_regions_ = std::move(clipped);
  const bool had_sheet_backdrop = sheet_backdrop_;
  sheet_backdrop_ = sheet_backdrop && !presentation_ && !hit_regions_.empty();
  if (had_sheet_backdrop && !sheet_backdrop_) {
    // A close inside the sheet does not send a native dismiss command. Return
    // focus to the opener of a native-command sheet if the overlay still owns
    // focus. An outside press already clears the opener before dispatch.
    auto* opener = return_focus_.view();
    return_focus_.SetView(nullptr);
    auto* focus_manager = GetFocusManager();
    if (opener && opener->IsDrawn() && focus_manager &&
        opener->GetFocusManager() == focus_manager &&
        Contains(focus_manager->GetFocusedView())) {
      opener->RequestFocus();
    }
  }
  SetVisible(!hit_regions_.empty());
  if (std::exchange(focus_on_report_, false) && GetVisible()) {
    RequestFocus();
  }
  return true;
}

bool MagicanNotifiersView::AnimateChipToSheet(
    const content::RenderFrameHost& frame,
    uint32_t revision,
    const gfx::RectF& source) {
  const gfx::RectF view_bounds(0, 0, width(), height());
  if (!CanBind(frame) || revision != revision_ || presentation_ || !IsDrawn() ||
      !layer() || source.IsEmpty() || width() <= 0 || height() <= 0 ||
      !GetWebContents() || !std::isfinite(source.x()) ||
      !std::isfinite(source.y()) || !std::isfinite(source.width()) ||
      !std::isfinite(source.height()) || !view_bounds.Contains(source)) {
    return false;
  }

  CancelChipToSheetAnimation();
  Profile* profile =
      Profile::FromBrowserContext(GetWebContents()->GetBrowserContext());
  const auto level = motion::MotionLevelFor(profile->GetPrefs());
  chip_to_sheet_duration_ = motion::DurationFor(level, motion::kDurSlow);
  if (chip_to_sheet_duration_.is_zero()) {
    layer()->SetTransform(gfx::Transform());
    return true;
  }

  chip_to_sheet_source_ = source;
  chip_to_sheet_started_ = base::TimeTicks::Now();
  TickChipToSheetAnimation();
  chip_to_sheet_timer_.Start(FROM_HERE, base::Milliseconds(16), this,
                             &MagicanNotifiersView::TickChipToSheetAnimation);
  return true;
}

void MagicanNotifiersView::TickChipToSheetAnimation() {
  if (!layer() || !IsDrawn() || !GetWebContents()) {
    CancelChipToSheetAnimation();
    return;
  }
  const double progress =
      std::clamp((base::TimeTicks::Now() - chip_to_sheet_started_) /
                     chip_to_sheet_duration_,
                 0.0, 1.0);
  const double settled = motion::EaseSettle(progress);
  const float scale_x = chip_to_sheet_source_.width() / width();
  const float scale_y = chip_to_sheet_source_.height() / height();
  gfx::Transform transform;
  transform.Translate(chip_to_sheet_source_.x() * (1.0 - settled),
                      chip_to_sheet_source_.y() * (1.0 - settled));
  transform.Scale(1.0 + (scale_x - 1.0) * (1.0 - settled),
                  1.0 + (scale_y - 1.0) * (1.0 - settled));
  layer()->SetTransform(transform);
  if (progress >= 1.0) {
    chip_to_sheet_timer_.Stop();
    layer()->SetTransform(gfx::Transform());
  }
}

void MagicanNotifiersView::CancelChipToSheetAnimation() {
  chip_to_sheet_timer_.Stop();
  chip_to_sheet_source_ = gfx::RectF();
  chip_to_sheet_started_ = base::TimeTicks();
  chip_to_sheet_duration_ = base::TimeDelta();
  if (layer()) {
    layer()->SetTransform(gfx::Transform());
  }
}

bool MagicanNotifiersView::GetHitTestMask(SkPath* mask) const {
  SkPathBuilder path;
  if (sheet_backdrop_) {
    path.addRect(SkRect::MakeWH(width(), height()));
    *mask = path.detach();
    return true;
  }
  for (const gfx::Rect& region : hit_regions_) {
    path.addRect(SkRect::MakeXYWH(region.x(), region.y(), region.width(),
                                  region.height()));
  }
  *mask = path.detach();
  return true;
}

void MagicanNotifiersView::DidStartNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    pending_navigation_ = navigation->GetNavigationId();
    ResetHitRegions();
  }
}

void MagicanNotifiersView::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() &&
      pending_navigation_ == navigation->GetNavigationId()) {
    pending_navigation_.reset();
    ResetHitRegions();
  }
}

void MagicanNotifiersView::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  pending_navigation_.reset();
  ResetHitRegions();
}

void MagicanNotifiersView::ResetHitRegions() {
  CancelChipToSheetAnimation();
  ++revision_;
  runs_fallback_revision_.reset();
  focus_on_report_ = false;
  return_focus_.SetView(nullptr);
  hit_regions_.clear();
  sheet_backdrop_ = false;
  SetVisible(false);
  if (runs_attention_) {
    runs_attention_.Run(false, nullptr);
  }
  geometry_observers_.Notify();
}

BEGIN_METADATA(MagicanNotifiersView)
END_METADATA

}  // namespace magican
