// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/settings_local_state.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/file_path.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::settings_ui {
namespace {

constexpr char kStoreFile[] = "Magican Desktop State.json";
constexpr char kBadRequest[] = "Invalid local Magican state request";
constexpr char kStoreUnavailable[] = "Local Magican state is unavailable";
constexpr char kChanged[] =
    "Local Magican state changed. Refresh and try again.";

base::DictValue Error(const char* message) {
  return base::DictValue().Set("ok", false).Set("error", message);
}

bool IsIdentifier(const std::string* id) {
  return id && !id->empty() && id->size() <= 512 &&
         std::ranges::none_of(*id,
                              [](char ch) { return base::IsAsciiControl(ch); });
}

bool IsSessionId(const std::string* id) {
  return IsIdentifier(id) && std::ranges::all_of(*id, [](char ch) {
           return base::IsAsciiAlphaNumeric(ch) || ch == '-' || ch == '_';
         });
}

bool IsNullableId(const base::Value* value, bool session) {
  return value &&
         (value->is_none() || (session ? IsSessionId(value->GetIfString())
                                       : IsIdentifier(value->GetIfString())));
}

std::optional<std::string> StoreKey(const base::DictValue* key,
                                    const GURL& engine,
                                    bool onboarding) {
  const auto* origin = key ? key->FindString("origin") : nullptr;
  if (!origin || origin->size() > 2048 ||
      key->size() != (onboarding ? 2u : 4u)) {
    return std::nullopt;
  }
  const GURL hint(*origin);
  if (hint.has_username() || hint.has_password() || hint.has_query() ||
      hint.has_ref() || hint.path() != "/" ||
      !url::Origin::Create(engine).IsSameOriginWith(hint)) {
    return std::nullopt;
  }
  base::ListValue parts;
  parts.Append(url::Origin::Create(engine).Serialize());
  if (onboarding) {
    const auto* scope = key->FindString("scope");
    if (!IsIdentifier(scope)) {
      return std::nullopt;
    }
    parts.Append(*scope);
  } else {
    for (const char* name : {"principal", "workspace", "threadId"}) {
      const auto* field = key->FindString(name);
      if (!IsIdentifier(field)) {
        return std::nullopt;
      }
      parts.Append(*field);
    }
  }
  return base::WriteJson(parts);
}

bool ValidProgress(const base::DictValue& values) {
  for (const auto [name, value] : values) {
    if (name == "modelId" || name == "restartFrom") {
      if (!IsNullableId(&value, false)) {
        return false;
      }
    } else if (name == "activationRequired" || name == "completed" ||
               name == "setupStarted") {
      if (!value.is_bool()) {
        return false;
      }
    } else {
      return false;
    }
  }
  return true;
}

std::optional<base::DictValue> ReadState(const base::FilePath& path) {
  const auto json = settings::ReadConfigFile(path);
  if (!json) {
    return std::nullopt;
  }
  if (json->empty()) {
    return base::DictValue();
  }
  return base::JSONReader::ReadDict(*json, base::JSON_PARSE_RFC);
}

bool WriteState(const base::FilePath& path, const base::DictValue& state) {
  const auto json = base::WriteJson(state);
  return json && settings::WriteConfigFile(path, *json);
}

base::DictValue HandleOnboarding(LocalStateCommand command,
                                 const base::DictValue& args,
                                 const base::FilePath& path,
                                 base::DictValue& state,
                                 const std::string& key) {
  base::DictValue progress = base::DictValue()
                                 .Set("modelId", base::Value())
                                 .Set("restartFrom", base::Value())
                                 .Set("activationRequired", false)
                                 .Set("completed", false)
                                 .Set("setupStarted", false);
  int revision = 0;
  auto* all = state.EnsureDict("onboarding");
  if (const auto* value = all->Find(key)) {
    const auto* record = value->GetIfDict();
    const auto saved_revision =
        record ? record->FindInt("revision") : std::nullopt;
    const auto* saved_progress =
        record ? record->FindDict("progress") : nullptr;
    if (!saved_revision || *saved_revision <= 0 || !saved_progress ||
        !ValidProgress(*saved_progress)) {
      return Error(kStoreUnavailable);
    }
    revision = *saved_revision;
    progress.Merge(saved_progress->Clone());
  }

  if (command == LocalStateCommand::kOnboardingGet) {
    return base::DictValue()
        .Set("ok", true)
        .Set("progress", std::move(progress))
        .Set("revision", revision);
  }
  const auto* patch = args.FindDict("patch");
  const auto expected = args.FindInt("expectedRevision");
  if (!patch || !expected || *expected < 0 || !ValidProgress(*patch)) {
    return Error(kBadRequest);
  }
  if (revision != *expected) {
    return Error(kChanged);
  }
  if (revision == std::numeric_limits<int>::max()) {
    return Error(kStoreUnavailable);
  }
  progress.Merge(patch->Clone());
  ++revision;
  all->Set(key, base::DictValue()
                    .Set("progress", std::move(progress))
                    .Set("revision", revision));
  return WriteState(path, state)
             ? base::DictValue().Set("ok", true).Set("revision", revision)
             : Error(kStoreUnavailable);
}

base::DictValue HandleConversation(LocalStateCommand command,
                                   const base::DictValue& args,
                                   const base::FilePath& path,
                                   base::DictValue& state,
                                   const std::string& key) {
  auto* all = state.EnsureDict("conversations");
  const auto* value = all->Find(key);
  const auto* saved = value ? value->GetIfString() : nullptr;
  if (value && !IsSessionId(saved)) {
    return Error(kStoreUnavailable);
  }
  const base::Value current = saved ? base::Value(*saved) : base::Value();
  if (command == LocalStateCommand::kConversationGet) {
    return base::DictValue().Set("ok", true).Set("sessionId", current.Clone());
  }
  const auto* session_id = args.FindString("sessionId");
  const auto* change = args.FindDict("change");
  const auto* reason = change ? change->FindString("reason") : nullptr;
  if (!IsSessionId(session_id) || !reason) {
    return Error(kBadRequest);
  }
  if (*reason == "resume") {
    const auto* expected = change->Find("expectedSessionId");
    if (change->size() != 2 || !IsNullableId(expected, true)) {
      return Error(kBadRequest);
    }
    if (*expected != current) {
      return Error(kChanged);
    }
  } else if (change->size() != 1 || (*reason != "new" && *reason != "select")) {
    return Error(kBadRequest);
  }
  if (saved && *saved == *session_id) {
    return base::DictValue().Set("ok", true).Set("changed", false);
  }
  all->Set(key, *session_id);
  return WriteState(path, state)
             ? base::DictValue().Set("ok", true).Set("changed", true)
             : Error(kStoreUnavailable);
}

}  // namespace

base::DictValue RunLocalStateCommand(LocalStateCommand command,
                                     const base::FilePath& profile_path,
                                     const GURL& engine,
                                     const base::DictValue& args) {
  const bool onboarding = command == LocalStateCommand::kOnboardingGet ||
                          command == LocalStateCommand::kOnboardingPatch;
  const bool read = command == LocalStateCommand::kOnboardingGet ||
                    command == LocalStateCommand::kConversationGet;
  const auto key = StoreKey(args.FindDict("key"), engine, onboarding);
  if (!key || !profile_path.IsAbsolute() || args.size() != (read ? 1u : 3u)) {
    return Error(kBadRequest);
  }

  // Profile directories have one browser owner. Serialize all of its reads,
  // compare-and-set checks and atomic writes across bridge worker tasks.
  static base::NoDestructor<base::Lock> state_lock;
  base::AutoLock lock(*state_lock);
  const auto path = profile_path.AppendASCII(kStoreFile);
  auto state = ReadState(path);
  if (!state ||
      (state->contains("onboarding") && !state->FindDict("onboarding")) ||
      (state->contains("conversations") && !state->FindDict("conversations"))) {
    return Error(kStoreUnavailable);
  }
  return onboarding ? HandleOnboarding(command, args, path, *state, *key)
                    : HandleConversation(command, args, path, *state, *key);
}

}  // namespace magican::settings_ui
