// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/first_drop_note_source.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string_view>
#include <utility>

#include "base/crypto/sha2.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/supports_user_data.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::welcome::first_drop {
namespace {

constexpr size_t kMaxIdBytes = 128;
constexpr size_t kMaxTextBytes = 4096;
constexpr size_t kMaxNoteSources = 32;
constexpr auto kNoteSourceLifetime = base::Minutes(5);
constexpr char kNoteSourcesKey[] = "magican.welcome.first_drop.note_sources";

struct NoteSourceRecord {
  base::DictValue scope;
  std::string request_id;
  std::string offer_id;
  std::string selection_sha256;
  std::string principal;
  std::string workspace;
  content::WeakDocumentPtr document;
  GURL url;
  base::TimeTicks expiry;
};

class NoteSourceStore : public base::SupportsUserData::Data {
 public:
  std::map<std::string, NoteSourceRecord> sources;
};

NoteSourceStore& GetNoteSourceStore(Profile& profile) {
  auto* store =
      static_cast<NoteSourceStore*>(profile.GetUserData(kNoteSourcesKey));
  if (!store) {
    profile.SetUserData(kNoteSourcesKey, std::make_unique<NoteSourceStore>());
    store = static_cast<NoteSourceStore*>(profile.GetUserData(kNoteSourcesKey));
  }
  return *store;
}

bool IsId(std::string_view value) {
  return !value.empty() && value.size() <= kMaxIdBytes &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

bool IsDigest(std::string_view value) {
  return value.size() == 64 &&
         base::ContainsOnlyChars(value, "0123456789abcdef");
}

bool IsScope(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& scope = value->GetDict();
  const auto* engine = scope.FindString("engine_id");
  const auto* setup = scope.FindString("setup_id");
  const auto* id = scope.FindString("scope_id");
  return scope.size() == 3 && engine && IsId(*engine) && setup &&
         IsId(*setup) && id && IsId(*id);
}

bool IsId(const base::Value* value) {
  return value && value->is_string() && IsId(value->GetString());
}

bool CanOfferNoteSource(content::WebContents& contents) {
  auto* frame = contents.GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      magican::NoAiTab(&contents)) {
    return false;
  }
  const GURL& url = frame->GetLastCommittedURL();
  return url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
         !url.has_password() && contents.GetVisibleURL() == url &&
         !contents.GetController().GetPendingEntry() &&
         !url::Origin::Create(chrome::GetMagicanUiOrigin())
              .IsSameOriginWith(url);
}

}  // namespace

base::expected<base::DictValue, std::string> BuildNoteQuizInput(
    Profile& profile,
    const base::DictValue& args,
    content::WeakDocumentPtr document,
    std::string text) {
  const auto* scope = args.FindDict("scope");
  const auto* request_id = args.FindString("request_id");
  const auto* offer_id = args.FindString("page_offer_id");
  auto* frame = document.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  if (!profile.IsRegularProfile() || profile.IsOffTheRecord() ||
      !IsScope(scope) || !request_id || !IsId(*request_id) || !contents ||
      !offer_id || !IsId(*offer_id) || args.Find("page_offer_ids") ||
      contents->GetBrowserContext() != &profile ||
      contents->GetPrimaryMainFrame() != frame ||
      !CanOfferNoteSource(*contents) || text.empty() ||
      text.size() > kMaxTextBytes || !base::IsStringUTF8(text) ||
      text.find('\0') != std::string::npos ||
      base::TrimWhitespaceASCII(text, base::TRIM_ALL).empty()) {
    return base::unexpected(std::string("page_denied"));
  }

  auto& store = GetNoteSourceStore(profile).sources;
  const base::TimeTicks now = base::TimeTicks::Now();
  std::erase_if(store, [now](const auto& item) {
    return item.second.expiry <= now ||
           !item.second.document.AsRenderFrameHostIfValid();
  });
  if (store.size() >= kMaxNoteSources) {
    return base::unexpected(std::string("unavailable"));
  }
  std::string source_id = base::UnguessableToken::Create().ToString();
  const std::string digest =
      base::ToLowerASCII(base::HexEncode(base::SHA256HashString(text)));
  store.emplace(source_id,
                NoteSourceRecord{.scope = scope->Clone(),
                                 .request_id = *request_id,
                                 .offer_id = *offer_id,
                                 .selection_sha256 = digest,
                                 .document = document,
                                 .url = frame->GetLastCommittedURL(),
                                 .expiry = now + kNoteSourceLifetime});
  return base::DictValue()
      .Set("source_id", std::move(source_id))
      .Set("selected_text", std::move(text));
}

bool CheckNoteQuizSource(Profile& profile, const base::DictValue& params) {
  const auto* principal = params.FindString("principal");
  const auto* workspace = params.FindString("workspace");
  const auto* engine_id = params.FindString("engineId");
  const auto* setup_id = params.FindString("setupId");
  const auto* scope_id = params.FindString("scopeId");
  const auto* request_id = params.FindString("requestId");
  const auto* source_id = params.FindString("sourceId");
  const auto* digest = params.FindString("selectionSha256");
  if (params.size() != 8 || !principal || !IsId(*principal) || !workspace ||
      !IsId(*workspace) || !engine_id || !IsId(*engine_id) || !setup_id ||
      !IsId(*setup_id) || !scope_id || !IsId(*scope_id) || !request_id ||
      !IsId(*request_id) || !source_id || !IsId(*source_id) || !digest ||
      !IsDigest(*digest) || !profile.IsRegularProfile() ||
      profile.IsOffTheRecord()) {
    return false;
  }
  auto& sources = GetNoteSourceStore(profile).sources;
  const auto source = sources.find(*source_id);
  if (source == sources.end() ||
      base::TimeTicks::Now() >= source->second.expiry ||
      source->second.selection_sha256 != *digest ||
      source->second.request_id != *request_id ||
      *source->second.scope.FindString("engine_id") != *engine_id ||
      *source->second.scope.FindString("setup_id") != *setup_id ||
      *source->second.scope.FindString("scope_id") != *scope_id) {
    return false;
  }
  auto* frame = source->second.document.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  if (!contents || contents->GetBrowserContext() != &profile ||
      contents->GetPrimaryMainFrame() != frame ||
      frame->GetLastCommittedURL() != source->second.url ||
      !CanOfferNoteSource(*contents)) {
    return false;
  }
  if (source->second.principal.empty()) {
    source->second.principal = *principal;
    source->second.workspace = *workspace;
  }
  return source->second.principal == *principal &&
         source->second.workspace == *workspace;
}

}  // namespace magican::welcome::first_drop
