// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_theme_bindings.h"

#include <array>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/json/string_escape.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/trace_event/trace_event.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/renderer/render_frame.h"
#include "gin/arguments.h"
#include "gin/converter.h"
#include "gin/function_template.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/public/platform/scheduler/web_agent_group_scheduler.h"
#include "third_party/blink/public/platform/web_string.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_element.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "url/gurl.h"
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8.h"

namespace magican {
namespace {

// Same cap as magican::theme::kMaxThemeIdLength. The browser checks again.
constexpr size_t kMaxThemeIdLength = 64;

// Adds theme.setTheme on the existing window.magican object when that
// object is absent or is a plain object without its own theme property.
constexpr char kInstallTheme[] = R"js(
  (setTheme, getPreference, setPreference, publishAppearance, picker,
   setLook, isPicker) => {
    const existing = window.magican;
    let root = existing;
    if (existing == null) {
      root = {};
      Object.defineProperty(window, 'magican', {value: root});
    } else if (typeof existing !== 'object') {
      return false;
    }
    if (Object.prototype.hasOwnProperty.call(root, 'theme')) {
      return false;
    }
    const theme = {
      isPicker,
      getPreference() {
        return new Promise(resolve => getPreference(
            (theme, autoFamily) => resolve({theme, autoFamily})));
      },
      setPreference(id, autoFamily) {
        if (typeof id === 'string' && typeof autoFamily === 'string') {
          setPreference(id, autoFamily);
        }
      },
      get look() {
        const value = document.documentElement &&
            document.documentElement.dataset.look;
        return value === 'terminal' ? 'terminal' : 'standard';
      },
      setLook(look) {
        if (look !== 'standard' && look !== 'terminal') {
          return Promise.resolve(false);
        }
        return new Promise(resolve => setLook(resolve, look));
      },
      setTheme(id) {
        if (typeof id === 'string') {
          setTheme(id);
        }
      },
      publishAppearance(name, tokens, motion) {
        if (typeof name === 'string' && tokens && typeof tokens === 'object' &&
            typeof motion === 'string') {
          publishAppearance(name, tokens, motion);
        }
      },
    };
    if (isPicker) {
      Object.assign(theme, {
        previewTheme(id) {
          if (typeof id === 'string') picker('preview', id);
        },
        clearPreview() { picker('clear'); },
        applyPickerTheme(id, autoFamily) {
          if (typeof id !== 'string' || typeof autoFamily !== 'string') {
            return Promise.resolve(false);
          }
          return new Promise(resolve => picker('apply', resolve, id, autoFamily));
        },
        closePicker() { picker('close'); },
        reportPickerHeight(height) {
          if (Number.isFinite(height) && height > 0 && height <= 32768) {
            picker('height', Math.ceil(height));
          }
        },
      });
    }
    Object.defineProperty(root, 'theme', {value: Object.freeze(theme)});
    return true;
  }
)js";

}  // namespace

ThemeBindings::ThemeBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

ThemeBindings::~ThemeBindings() = default;

void ThemeBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                           int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return;
  }
  // Candidate filter only. The browser checks the validated UI origin,
  // the regular profile, and the primary document. Production Mac uses
  // chrome-untrusted://magican-app, which Settings already admits here.
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  const bool loopback_candidate =
      url.SchemeIsHTTPOrHTTPS() && !url.has_username() && !url.has_password() &&
      (url.host() == "127.0.0.1" || url.host() == "localhost");
  if (!loopback_candidate && !chrome::IsPackagedMagicanUiUrl(url)) {
    return;
  }
  weak_factory_.InvalidateWeakPtrs();
  preference_observer_.reset();
  remote_.reset();
  context_.Reset(v8::Isolate::GetCurrent(), context);
  installed_ = false;
  look_.clear();
  ambient_state_.reset();
  Probe();
}

void ThemeBindings::DidCreateDocumentElement() {
  ApplyLook();
  ApplyAmbientState();
}

void ThemeBindings::DidFinishLoad() {
  if (!installed_ && !context_.IsEmpty()) {
    Probe();
  }
  ApplyLook();
  ApplyAmbientState();
}

void ThemeBindings::Probe() {
  if (!remote_.is_bound() || !remote_.is_connected()) {
    remote_.reset();
    render_frame()->GetBrowserInterfaceBroker().GetInterface(
        remote_.BindNewPipeAndPassReceiver());
  }
  remote_->Probe(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&ThemeBindings::Install, weak_factory_.GetWeakPtr()),
      false, false));
}

void ThemeBindings::WillReleaseScriptContext(v8::Local<v8::Context> context,
                                             int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    weak_factory_.InvalidateWeakPtrs();
    preference_observer_.reset();
    remote_.reset();
    context_.Reset();
    installed_ = false;
    look_.clear();
    ambient_state_.reset();
  }
}

void ThemeBindings::OnDestruct() {
  delete this;
}

void ThemeBindings::Install(bool admitted, bool is_picker) {
  if (!admitted || installed_ || context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  // Mojo delivers this outside V8. Blink's scoped microtask policy rejects
  // Script::Run unless a MicrotasksScope is already active.
  v8::MicrotasksScope microtasks_scope(
      context, v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Function> set_theme;
  v8::Local<v8::Function> get_preference;
  v8::Local<v8::Function> set_preference;
  v8::Local<v8::Function> publish_appearance;
  v8::Local<v8::Function> picker;
  v8::Local<v8::Function> set_look;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::SetTheme,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&set_theme) ||
      !gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::GetPreference,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&get_preference) ||
      !gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::SetPreference,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&set_preference) ||
      !gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::PublishAppearance,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&publish_appearance) ||
      !gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::PickerCommand,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&picker) ||
      !gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&ThemeBindings::SetLook,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&set_look)) {
    return;
  }
  v8::Local<v8::Script> script;
  v8::Local<v8::Value> factory;
  if (!v8::Script::Compile(context, gin::StringToV8(isolate, kInstallTheme))
           .ToLocal(&script) ||
      !script->Run(context).ToLocal(&factory) || !factory->IsFunction()) {
    return;
  }
  std::array<v8::Local<v8::Value>, 7> args = {
      set_theme,
      get_preference,
      set_preference,
      publish_appearance,
      picker,
      set_look,
      v8::Boolean::New(isolate, is_picker)};
  v8::Local<v8::Value> installed;
  if (!factory.As<v8::Function>()
           ->Call(context, v8::Undefined(isolate), args.size(), args.data())
           .ToLocal(&installed) ||
      !installed->BooleanValue(isolate)) {
    return;
  }
  installed_ = true;
  remote_->ObservePreference(preference_observer_.BindNewPipeAndPassRemote());
  render_frame()->ExecuteJavaScript(
      u"window.dispatchEvent(new Event('magicanthemeready'));");
}

void ThemeBindings::OnPreferenceChanged() {
  if (installed_ && !context_.IsEmpty()) {
    render_frame()->ExecuteJavaScript(
        u"window.dispatchEvent(new Event('magicanthemechange'));");
  }
}

void ThemeBindings::OnLookChanged(const std::string& look) {
  if (!installed_ || context_.IsEmpty()) {
    return;
  }
  look_ = look == "terminal" ? "terminal" : "standard";
  ApplyLook();
  render_frame()->ExecuteJavaScript(base::UTF8ToUTF16(base::StrCat(
      {"window.dispatchEvent(new CustomEvent('magicanlookchange', {detail: ",
       base::GetQuotedJSONString(look_), "}));"})));
}

void ThemeBindings::ApplyLook() {
  if (!installed_ || look_.empty() || context_.IsEmpty()) {
    return;
  }
  auto root = render_frame()->GetWebFrame()->GetDocument().DocumentElement();
  if (!root.IsNull()) {
    root.SetAttribute(blink::WebString::FromAscii("data-look"),
                      blink::WebString::FromAscii(look_));
  }
}

void ThemeBindings::OnAmbientStateChanged(
    chrome::mojom::MagicanAmbientState state) {
  if (installed_ && !context_.IsEmpty()) {
    ambient_state_ = state;
    ApplyAmbientState();
  }
}

void ThemeBindings::ApplyAmbientState() {
  if (!installed_ || !ambient_state_ || context_.IsEmpty()) {
    return;
  }
  auto root = render_frame()->GetWebFrame()->GetDocument().DocumentElement();
  if (root.IsNull()) {
    return;
  }
  using State = chrome::mojom::MagicanAmbientState;
  const char* value = "inactive";
  if (*ambient_state_ == State::kRunning) {
    value = "running";
  } else if (*ambient_state_ == State::kPaused) {
    value = "paused";
  }
  root.SetAttribute(blink::WebString::FromAscii("data-magican-ambient"),
                    blink::WebString::FromAscii(value));
}

void ThemeBindings::OnPreviewChanged(const std::string& theme_id) {
  if (installed_ && !context_.IsEmpty()) {
    TRACE_EVENT_INSTANT("ui", "ThemePreview.RendererDispatch", "theme",
                        theme_id);
    render_frame()->ExecuteJavaScript(base::UTF8ToUTF16(base::StrCat(
        {"window.dispatchEvent(new CustomEvent('magicanthemepreviewchange', "
         "{detail: ",
         base::GetQuotedJSONString(theme_id), "}));"})));
  }
}

void ThemeBindings::PickerCommand(gin::Arguments* arguments) {
  std::string command;
  if (!arguments->GetNext(&command)) {
    return;
  }
  if (command == "apply") {
    ApplyPickerTheme(arguments);
    return;
  }
  if (!remote_.is_connected()) {
    return;
  }
  if (command == "preview") {
    std::string id;
    if (arguments->GetNext(&id) && id.size() <= kMaxThemeIdLength) {
      remote_->PreviewTheme(id);
    }
  } else if (command == "clear") {
    remote_->ClearPreview();
  } else if (command == "close") {
    remote_->ClosePicker();
  } else if (command == "height") {
    int height = 0;
    if (arguments->GetNext(&height)) {
      remote_->ReportPickerHeight(height);
    }
  }
}

void ThemeBindings::ApplyPickerTheme(gin::Arguments* arguments) {
  v8::Local<v8::Function> callback;
  if (!arguments->GetNext(&callback)) {
    return;
  }
  v8::Global<v8::Function> persistent(v8::Isolate::GetCurrent(), callback);
  std::string id;
  std::string family;
  if (!arguments->GetNext(&id) || !arguments->GetNext(&family) ||
      id.size() > kMaxThemeIdLength || family.size() > kMaxThemeIdLength ||
      !remote_.is_connected()) {
    ReplyWithSaved(std::move(persistent), false);
    return;
  }
  remote_->ApplyPickerTheme(
      id, family,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&ThemeBindings::ReplyWithSaved,
                         weak_factory_.GetWeakPtr(), std::move(persistent)),
          false));
}

void ThemeBindings::ReplyWithSaved(v8::Global<v8::Function> callback,
                                   bool saved) {
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Value> result = v8::Boolean::New(isolate, saved);
  std::ignore =
      callback.Get(isolate)->Call(context, v8::Undefined(isolate), 1, &result);
}

void ThemeBindings::SetLook(gin::Arguments* arguments) {
  v8::Local<v8::Function> callback;
  if (!arguments->GetNext(&callback)) {
    return;
  }
  v8::Global<v8::Function> persistent(v8::Isolate::GetCurrent(), callback);
  std::string look;
  if (!arguments->GetNext(&look) ||
      (look != "standard" && look != "terminal") || !remote_.is_connected()) {
    ReplyWithSaved(std::move(persistent), false);
    return;
  }
  remote_->SetLook(look, mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                             base::BindOnce(&ThemeBindings::ReplyWithSaved,
                                            weak_factory_.GetWeakPtr(),
                                            std::move(persistent)),
                             false));
}

void ThemeBindings::SetTheme(gin::Arguments* arguments) {
  std::string id;
  if (!arguments->GetNext(&id) || id.size() > kMaxThemeIdLength ||
      !remote_.is_connected()) {
    return;
  }
  remote_->SetTheme(id);
}

void ThemeBindings::PublishAppearance(gin::Arguments* arguments) {
  std::string name;
  v8::Local<v8::Value> tokens_value;
  std::string motion;
  if (!arguments->GetNext(&name) || !arguments->GetNext(&tokens_value) ||
      !arguments->GetNext(&motion) || !tokens_value->IsObject() ||
      tokens_value->IsArray() || name.size() > kMaxThemeIdLength ||
      (motion != "full" && motion != "calm" && motion != "still") ||
      !remote_.is_connected()) {
    return;
  }
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::HandleScope handles(isolate);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Context> context = isolate->GetCurrentContext();
  v8::Local<v8::Object> token_object = tokens_value.As<v8::Object>();
  v8::Local<v8::Array> names;
  if (!token_object->GetOwnPropertyNames(context).ToLocal(&names) ||
      names->Length() == 0 || names->Length() > 64) {
    return;
  }
  std::vector<std::pair<std::string, std::string>> pairs;
  pairs.reserve(names->Length());
  for (uint32_t i = 0; i < names->Length(); ++i) {
    v8::Local<v8::Value> key;
    v8::Local<v8::Value> value;
    std::string key_text;
    std::string value_text;
    if (!names->Get(context, i).ToLocal(&key) ||
        !token_object->Get(context, key).ToLocal(&value) ||
        !gin::ConvertFromV8(isolate, key, &key_text) ||
        !gin::ConvertFromV8(isolate, value, &value_text) ||
        key_text.size() > 64 || value_text.size() > 512) {
      return;
    }
    pairs.emplace_back(std::move(key_text), std::move(value_text));
  }
  remote_->PublishAppearance(
      name, base::flat_map<std::string, std::string>(std::move(pairs)), motion);
}

void ThemeBindings::GetPreference(gin::Arguments* arguments) {
  v8::Local<v8::Function> callback;
  if (!arguments->GetNext(&callback)) {
    return;
  }
  v8::Global<v8::Function> persistent(v8::Isolate::GetCurrent(), callback);
  if (!remote_.is_connected()) {
    ReplyWithPreference(std::move(persistent), "", "");
    return;
  }
  remote_->GetPreference(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&ThemeBindings::ReplyWithPreference,
                     weak_factory_.GetWeakPtr(), std::move(persistent)),
      std::string(), std::string()));
}

void ThemeBindings::ReplyWithPreference(v8::Global<v8::Function> callback,
                                        const std::string& theme_id,
                                        const std::string& auto_family) {
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  // The preference callback is page script. Run its reactions before return.
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  std::array<v8::Local<v8::Value>, 2> args = {
      gin::StringToV8(isolate, theme_id),
      gin::StringToV8(isolate, auto_family)};
  std::ignore = callback.Get(isolate)->Call(context, v8::Undefined(isolate),
                                            args.size(), args.data());
}

void ThemeBindings::SetPreference(gin::Arguments* arguments) {
  std::string id;
  std::string family;
  if (!arguments->GetNext(&id) || !arguments->GetNext(&family) ||
      id.size() > kMaxThemeIdLength || family.size() > kMaxThemeIdLength ||
      !remote_.is_connected()) {
    return;
  }
  remote_->SetPreference(id, family);
}

}  // namespace magican
