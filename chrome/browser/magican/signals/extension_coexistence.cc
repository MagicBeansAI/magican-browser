// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/extension_coexistence.h"

#include "base/notreached.h"
#include "extensions/buildflags/buildflags.h"

#if BUILDFLAG(ENABLE_EXTENSIONS)
#include <memory>

#include "base/files/file_path.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest_handlers/content_scripts_handler.h"
#include "extensions/common/user_script.h"
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)

namespace magican::signals {

namespace {

#if BUILDFLAG(ENABLE_EXTENSIONS)
bool DeclaresScript(const extensions::Extension& extension,
                    std::string_view name) {
  for (const std::unique_ptr<extensions::UserScript>& script :
       extensions::ContentScriptsInfo::GetContentScripts(&extension)) {
    for (const std::unique_ptr<extensions::UserScript::Content>& js :
         script->js_scripts()) {
      if (js->relative_path().BaseName().MaybeAsASCII() == name) {
        return true;
      }
    }
  }
  return false;
}
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)

}  // namespace

std::string_view DutyScriptName(SignalsDuty duty) {
  switch (duty) {
    case SignalsDuty::kAmbient:
      return "ambient_browsing.js";
    case SignalsDuty::kWhatsApp:
      return "whatsapp_call_page.js";
  }
  NOTREACHED();
}

bool IsDutyDormant(content::BrowserContext* context, SignalsDuty duty) {
#if BUILDFLAG(ENABLE_EXTENSIONS)
  extensions::ExtensionRegistry* registry =
      context ? extensions::ExtensionRegistry::Get(context) : nullptr;
  if (!registry) {
    return false;
  }
  const std::string_view name = DutyScriptName(duty);
  for (const scoped_refptr<const extensions::Extension>& extension :
       registry->enabled_extensions()) {
    if (DeclaresScript(*extension, name)) {
      return true;
    }
  }
#endif  // BUILDFLAG(ENABLE_EXTENSIONS)
  return false;
}

}  // namespace magican::signals
