// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_ui.h"

#include <cmath>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/scoped_observation.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#include "chrome/browser/magican/welcome/welcome_constants.h"
#include "chrome/browser/magican/welcome/welcome_resources.h"
#include "chrome/browser/magican/welcome/welcome_speech_mac.h"
#include "chrome/browser/magican/welcome/welcome_window.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/common/url_constants.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/native_theme/native_theme.h"
#include "ui/native_theme/native_theme_observer.h"
#include "url/gurl.h"

namespace magican::welcome {
namespace {

bool IsRegularProfile(content::BrowserContext* context) {
  auto* profile = context ? Profile::FromBrowserContext(context) : nullptr;
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord();
}

std::string_view Resource(std::string_view path) {
  if (path.empty()) {
    return kWelcomeHtml;
  }
  if (path == "welcome.js") {
    return kWelcomeJs;
  }
  if (path == "welcome.css") {
    return kWelcomeCss;
  }
  if (path == "welcome-bridge.js" && HasWelcomeAssets()) {
    return kWelcomeBridgeJs;
  }
  return {};
}

bool IsShortString(const base::Value* value, size_t maximum = 128) {
  return value && value->is_string() && !value->GetString().empty() &&
         value->GetString().size() <= maximum;
}

bool IsOneOf(const base::Value* value,
             std::initializer_list<std::string_view> choices) {
  if (!value || !value->is_string()) {
    return false;
  }
  for (std::string_view choice : choices) {
    if (value->GetString() == choice) {
      return true;
    }
  }
  return false;
}

bool IsSequence(const base::Value* value) {
  if (!value) {
    return false;
  }
  if (value->is_int()) {
    return value->GetInt() >= 0;
  }
  constexpr double kMaxExactJsInteger = 9007199254740991.0;
  return value->is_double() && value->GetDouble() >= 0 &&
         value->GetDouble() <= kMaxExactJsInteger &&
         std::trunc(value->GetDouble()) == value->GetDouble();
}

// SetupWrite identifies the current setup revision. A renderer-provided ID
// carries no authority. A live adapter must get authority from the browser.
bool IsSetupWrite(const base::DictValue& args) {
  const auto* setup_id = args.Find("setup_id");
  return IsShortString(args.Find("engine_id")) && setup_id &&
         (setup_id->is_none() || IsShortString(setup_id)) &&
         IsSequence(args.Find("expected_revision")) &&
         IsShortString(args.Find("idempotency_key"));
}

bool IsPlan(const base::Value* value) {
  if (!value || !value->is_dict()) {
    return false;
  }
  const auto& choices = value->GetDict();
  const auto* models = choices.FindList("models");
  const auto* harnesses = choices.FindList("harnesses");
  if (choices.size() != 5 || !models || models->size() > 3 || !harnesses ||
      harnesses->size() > 32 ||
      !IsOneOf(choices.Find("source"),
               {"credits", "local", "byok", "linked"}) ||
      !choices.FindBool("remote_embeddings").has_value() ||
      !choices.FindBool("decision_optimization").has_value()) {
    return false;
  }
  for (const auto& model : *models) {
    if (!IsOneOf(&model, {"generation", "decision", "distillation"})) {
      return false;
    }
  }
  for (const auto& harness : *harnesses) {
    if (!IsShortString(&harness, 64)) {
      return false;
    }
  }
  return true;
}

bool IsSpeechId(const std::string* id) {
  return id && id->size() == 36 && base::Uuid::ParseLowercase(*id).is_valid();
}

bool IsValidRequest(std::string_view operation, const base::DictValue& args) {
  if (operation == "speechAttach" || operation == "speechDetach" ||
      operation == "speechStart") {
    return args.size() == 1 && IsSpeechId(args.FindString("targetId"));
  }
  if (operation == "speechRelease" || operation == "speechCancel") {
    return args.size() == 2 && IsSpeechId(args.FindString("targetId")) &&
           IsSpeechId(args.FindString("captureId"));
  }
  if (operation == "getAppearance") {
    return args.empty();
  }
  if (operation == "setAppearance") {
    const auto* family = args.FindString("autoFamily");
    return args.size() == 2 && IsShortString(args.Find("theme"), 64) &&
           family && family->size() <= 64;
  }
  if (operation == "getSnapshot") {
    return args.empty();
  }
  if (operation == "watch") {
    return args.size() == 3 && IsShortString(args.Find("setup_id")) &&
           IsSequence(args.Find("after")) &&
           IsShortString(args.Find("subscription_id"));
  }
  if (operation == "unwatch") {
    return args.size() == 1 && IsShortString(args.Find("subscription_id"));
  }
  if (operation == "previewVoice") {
    return args.size() == 2 && IsShortString(args.Find("voice_id")) &&
           IsShortString(args.Find("text"), 1000);
  }
  if (operation == "requestPermission") {
    return args.size() == 1 && IsOneOf(args.Find("permission"), {"microphone"});
  }
  if (args.size() != 5 || !IsSetupWrite(args)) {
    return false;
  }
  if (operation == "plan") {
    return IsPlan(args.Find("choices"));
  }
  if (operation == "command") {
    return IsOneOf(args.Find("action"),
                   {"apply", "recheck", "pause", "resume", "retry", "cancel"});
  }
  return operation == "continueStep" &&
         IsOneOf(args.Find("step_id"),
                 {"account", "link", "provider", "embedding", "decision"});
}

class WelcomeMessageHandler : public content::WebUIMessageHandler,
                              public ui::NativeThemeObserver {
 public:
  WelcomeMessageHandler();
  ~WelcomeMessageHandler() override;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "magicanWelcomeInvoke",
        base::BindRepeating(&WelcomeMessageHandler::Invoke,
                            base::Unretained(this)));
  }

 private:
  void OnJavascriptDisallowed() override {
    native_theme_observation_.Reset();
    speech_.reset();
  }

  void OnNativeThemeUpdated(ui::NativeTheme* native_theme) override {
    if (IsJavascriptAllowed()) {
      FireWebUIListener(
          "magican-welcome-system-appearance",
          native_theme->preferred_color_scheme() ==
              ui::NativeTheme::PreferredColorScheme::kDark);
    }
  }

  base::DictValue AppearanceValue(Profile& profile) {
    const auto preference =
        theme::ReadAppearance(profile, /*include_frame=*/true);
    const bool dark =
        ui::NativeTheme::GetInstanceForNativeUi()->preferred_color_scheme() ==
        ui::NativeTheme::PreferredColorScheme::kDark;
    return base::DictValue()
        .Set("theme", preference.theme)
        .Set("autoFamily", preference.auto_family)
        .Set("committed", preference.committed)
        .Set("systemDark", dark);
  }

  void EmitSpeech(base::DictValue event) {
    if (IsJavascriptAllowed()) {
      FireWebUIListener("magican-welcome-speech-event", event);
    }
  }

  void ReplyError(const base::Value& callback_id,
                  std::string_view code,
                  std::string_view message) {
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue()
            .Set("ok", false)
            .Set("error",
                 base::DictValue().Set("code", code).Set("message", message)));
  }

  void Invoke(const base::ListValue& values) {
    auto* contents = web_ui()->GetWebContents();
    auto* frame = web_ui()->GetRenderFrameHost();
    if (!contents || !frame || frame != contents->GetPrimaryMainFrame() ||
        frame->GetWebUI() != web_ui() || !frame->IsActive() ||
        !IsRegularProfile(contents->GetBrowserContext()) || values.empty() ||
        !IsShortString(&values[0])) {
      return;
    }
    const GURL& url = frame->GetLastCommittedURL();
    if (url != GURL(kWelcomeUrl) && url != GURL(kWelcomeImportResumeUrl)) {
      return;
    }

    AllowJavascript();
    if (!IsPackagedWelcomeWindow(*contents)) {
      ReplyError(values[0], "wrong_surface",
                 "Open Welcome from browser Settings to use native setup.");
      return;
    }
    if (values.size() != 3 || !IsShortString(&values[1], 32) ||
        !values[2].is_dict() ||
        !IsValidRequest(values[1].GetString(), values[2].GetDict())) {
      ReplyError(values[0], "invalid_request", "Invalid Welcome request.");
      return;
    }

    const std::string& operation = values[1].GetString();
    if (operation.starts_with("speech")) {
      HandleSpeech(values[0], operation, values[2].GetDict(), *frame,
                   *contents);
      return;
    }
    auto* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (operation == "getAppearance") {
      if (!native_theme_observation_.IsObserving()) {
        native_theme_observation_.Observe(
            ui::NativeTheme::GetInstanceForNativeUi());
      }
      ResolveJavascriptCallback(
          values[0],
          base::DictValue()
              .Set("ok", true)
              .Set("value", AppearanceValue(*profile)));
      return;
    }
    if (operation == "setAppearance") {
      const auto& args = values[2].GetDict();
      if (!frame->ConsumeTransientUserActivation() ||
          !theme::SaveAppearance(*profile, *args.FindString("theme"),
                                 *args.FindString("autoFamily"))) {
        ReplyError(values[0], "appearance_unavailable",
                   "Could not save browser appearance.");
        return;
      }
      ResolveJavascriptCallback(
          values[0],
          base::DictValue()
              .Set("ok", true)
              .Set("value", AppearanceValue(*profile)));
      return;
    }
    // No setup, sign-in, model or permission changes are performed in this
    // slice. Activation is required for native prompts before adding them.
    if ((operation == "previewVoice" || operation == "requestPermission" ||
         operation == "continueStep") &&
        !frame->ConsumeTransientUserActivation()) {
      ReplyError(values[0], "interaction_required",
                 "Select that action in Welcome to continue.");
      return;
    }
    if (operation == "unwatch") {
      ResolveJavascriptCallback(
          values[0],
          base::DictValue().Set("ok", true).Set("value", base::Value()));
      return;
    }
    ReplyError(values[0], "setup_api_unavailable",
               "The native setup service is not connected yet.");
  }

  void HandleSpeech(const base::Value& callback_id,
                    std::string_view operation,
                    const base::DictValue& args,
                    content::RenderFrameHost& frame,
                    content::WebContents& contents) {
    const auto& target = *args.FindString("targetId");
    if (operation == "speechAttach") {
      if (!speech_) {
        speech_ = std::make_unique<WelcomeSpeech>(
            &contents, base::BindRepeating(&WelcomeMessageHandler::EmitSpeech,
                                           base::Unretained(this)));
      }
      speech_->Attach(target);
    } else if (operation == "speechStart") {
      if (!frame.ConsumeTransientUserActivation()) {
        ReplyError(callback_id, "interaction_required",
                   "Select the microphone to speak.");
        return;
      }
      if (!speech_ || !speech_->Start(target)) {
        ReplyError(callback_id, "voice_unavailable",
                   "The microphone is unavailable. You can type here.");
        return;
      }
    } else if (speech_) {
      if (operation == "speechDetach") {
        speech_->Detach(target);
      } else if (operation == "speechRelease") {
        speech_->Release(target, *args.FindString("captureId"));
      } else if (operation == "speechCancel") {
        speech_->Cancel(target, *args.FindString("captureId"));
      }
    }
    ResolveJavascriptCallback(
        callback_id,
        base::DictValue().Set("ok", true).Set("value", base::Value()));
  }

  std::unique_ptr<WelcomeSpeech> speech_;
  base::ScopedObservation<ui::NativeTheme, ui::NativeThemeObserver>
      native_theme_observation_{this};
};

WelcomeMessageHandler::WelcomeMessageHandler() = default;
WelcomeMessageHandler::~WelcomeMessageHandler() = default;

}  // namespace

bool HasWelcomeAssets() {
  return !kWelcomeJs.empty();
}

WelcomeUI::WelcomeUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  auto* context = web_ui->GetWebContents()->GetBrowserContext();
  if (!IsRegularProfile(context)) {
    return;
  }
  auto* source = content::WebUIDataSource::CreateAndAdd(context, kWelcomeHost);
  source->SetRequestFilter(
      base::BindRepeating(
          [](const std::string& path) { return !Resource(path).empty(); }),
      base::BindRepeating([](const std::string& path,
                             content::WebUIDataSource::GotDataCallback reply) {
        std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
            std::string(Resource(path))));
      }));
  // Svelte materializes compiled templates with innerHTML. Scripts are
  // embedded or come from Chromium's packaged WebUI runtime.
  source->DisableTrustedTypesCSP();
  using Directive = network::mojom::CSPDirectiveName;
  source->OverrideContentSecurityPolicy(
      Directive::ScriptSrc, "script-src 'self' chrome://resources;");
  source->OverrideContentSecurityPolicy(Directive::StyleSrc,
                                        "style-src 'self' 'unsafe-inline';");
  source->OverrideContentSecurityPolicy(Directive::ImgSrc,
                                        "img-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::FontSrc,
                                        "font-src 'self' data:;");
  source->OverrideContentSecurityPolicy(Directive::ConnectSrc,
                                        "connect-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FrameSrc,
                                        "frame-src 'none';");
  source->OverrideContentSecurityPolicy(Directive::FormAction,
                                        "form-action 'none';");
  source->OverrideContentSecurityPolicy(Directive::BaseURI, "base-uri 'none';");
  if (HasWelcomeAssets()) {
    web_ui->AddMessageHandler(std::make_unique<WelcomeMessageHandler>());
  }
}

WelcomeUI::~WelcomeUI() = default;

WelcomeUIConfig::WelcomeUIConfig()
    : content::DefaultWebUIConfig<WelcomeUI>(content::kChromeUIScheme,
                                             kWelcomeHost) {}

WelcomeUIConfig::~WelcomeUIConfig() = default;

bool WelcomeUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  return IsRegularProfile(context);
}

}  // namespace magican::welcome
