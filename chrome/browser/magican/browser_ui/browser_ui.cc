// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/browser_ui.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/supports_user_data.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/magican/browser_ui/everyday_magic_frames.h"
#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/browser/magican/theme/window_motion_lease.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/grit/browser_resources.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/common/url_constants.h"
#include "net/base/mime_util.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/resource/resource_bundle.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#endif

namespace magican::browser_ui {

std::string_view ResolveAssetPath(std::string_view path, bool asset_exists) {
  if (IsEverydayMagicFrameRoute(path) || IsVibeDevPreviewFramePath(path)) {
    return {};
  }
  if (asset_exists) {
    return path;
  }
  const std::string_view leaf = path.substr(path.rfind('/') + 1);
  if (path == "api" || path.starts_with("api/") || path == "health" ||
      path == "_app" || path.starts_with("_app/") || leaf.contains('.')) {
    return {};
  }
  return "index.html";
}

namespace {

constexpr char kEverydayMagicHostProbe[] = "/_magican/everyday-magic.txt";
constexpr char kSidePanelAutomationProbe[] =
    "/_magican/side-panel-automation.txt";
constexpr char kWindowMotionProbe[] = "/_magican/window-motion.json";
const char kEverydayMagicPanelKey[] = "magican.everyday_magic_panel";
const char kEverydayMagicSelectionKey[] = "magican.everyday_magic_selection";

class SelectionNavigationThrottle final : public content::NavigationThrottle {
 public:
  explicit SelectionNavigationThrottle(content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}
  ThrottleCheckResult WillStartRequest() override { return Check(); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return Check(); }
  const char* GetNameForLogging() override { return "MagicanSelection"; }

 private:
  ThrottleCheckResult Check() {
    auto* handle = navigation_handle();
    const GURL& url = handle->GetURL();
    if (!handle->IsInPrimaryMainFrame() || !chrome::IsPackagedMagicanUiUrl(url) ||
        url.path() != kEverydayMagicSelectionPath || url.has_query() ||
        (url.has_ref() && !handle->IsSameDocument())) {
      return CANCEL;
    }
    return PROCEED;
  }
};

std::optional<std::string> SidePanelAutomationStatus(
    content::WebContents* contents) {
  // Only the browser-owned Run panel may read this presentation signal.
  if (!contents || !contents->GetUserData(kEverydayMagicPanelKey)) {
    return std::nullopt;
  }
  const auto* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument()) {
    return std::nullopt;
  }
  const GURL& document = frame->GetLastCommittedURL();
  if (!chrome::IsPackagedMagicanUiUrl(document) ||
      (document.path() != "/side-panel" && document.path() != "/side-panel/")) {
    return std::nullopt;
  }
  if (!IsNativeAutomationEnabled()) {
    return "unavailable";
  }
  if (AutomationNeedsSignedBuild()) {
    return "needs_signing";
  }
  if (!IsAutomationProfile(contents->GetBrowserContext())) {
    return "unavailable";
  }
  return GetAutomationLink()->HasVerifiedControlConnection() ? "connected"
                                                             : "disconnected";
}

std::optional<std::string> ReadWindowMotion(content::WebContents* contents,
                                            const GURL& url) {
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      frame->GetParentOrOuterDocument() ||
      !chrome::IsPackagedMagicanUiUrl(frame->GetLastCommittedURL()) ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return std::nullopt;
  }
  const std::string document = base::NumberToString(frame->GetNavigationId());
  const auto query = url.query();
  auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* window =
      tab ? tab->GetBrowserWindowInterface() : nullptr;
#if BUILDFLAG(IS_MAC)
  if (!window) {
    window = startup::WorkspaceHostedViewOwner(*frame);
  }
#endif
  if (!window || window->IsDeleteScheduled() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetProfile() != contents->GetBrowserContext()) {
    return std::nullopt;
  }
  std::optional<int> moments;
  std::optional<bool> reserved;
  if (query != "hello") {
    constexpr std::string_view kMoments = "moments=";
    const std::string suffix = base::StrCat({"&document=", document});
    if (!query.ends_with(suffix)) {
      return std::nullopt;
    }
    const auto action = query.substr(0, query.size() - suffix.size());
    if (action.starts_with(kMoments) && action.size() == kMoments.size() + 1) {
      const char count = action.back();
      if (count < '0' || count > '2') {
        return std::nullopt;
      }
      moments = contents->GetVisibility() == content::Visibility::VISIBLE
                    ? count - '0'
                    : 0;
    } else {
      const auto split = action.find('=');
      if (split == std::string_view::npos) {
        return std::nullopt;
      }
      const auto verb = action.substr(0, split);
      const auto id = action.substr(split + 1);
      uint64_t request_id;
      if (id.empty() || id.size() > 19 ||
          id.find_first_not_of("0123456789") != std::string_view::npos ||
          !base::StringToUint64(id, &request_id) || request_id == 0) {
        return std::nullopt;
      }
      if (verb == "release") {
        motion::ReleaseWindowMotion(*window, *frame, request_id);
        reserved = false;
      } else {
        motion::WindowMotionKind kind;
        if (verb == "flourish") {
          kind = motion::WindowMotionKind::kFlourish;
        } else if (verb == "ambient") {
          kind = motion::WindowMotionKind::kAmbient;
        } else if (verb == "moment") {
          kind = motion::WindowMotionKind::kMoment;
        } else {
          return std::nullopt;
        }
        reserved = motion::ReserveWindowMotion(*window, *frame, kind, request_id);
      }
    }
  }
  const auto snapshot = motion::ReportWindowMotion(*window, *frame, moments);
  base::DictValue payload;
  payload.Set("window_id", snapshot.window_id);
  payload.Set("document", document);
  payload.Set("native_moments", snapshot.native_moments);
  payload.Set("reservation_version", 1);
  if (reserved.has_value()) {
    payload.Set("reserved", *reserved);
  }
  return base::WriteJson(payload);
}

std::string EverydayMagicHost(content::WebContents* contents) {
  if (!contents || !magican::everyday_magic::IsEnabled(
                       contents->GetBrowserContext())) {
    return {};
  }
  const auto* profile =
      Profile::FromBrowserContext(contents->GetBrowserContext());
  const auto* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsActive() || frame->IsErrorDocument()) {
    return {};
  }
  // WebContents returns the virtual magican:// URL. Use the actual document.
  const GURL& document = frame->GetLastCommittedURL();
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      !chrome::IsPackagedMagicanUiUrl(document)) {
    return {};
  }
  const std::string_view path = document.path();
  if (IsEverydayMagicSelectionDocument(*contents)) {
    return "selection";
  }
  if (contents->GetUserData(kEverydayMagicPanelKey)) {
    if (IsEverydayMagicEarDocument(*contents)) {
      return "ear";
    }
    if (path == chrome::kMagicanLegacyThreadDocumentPath || path == "/loom" ||
        path == "/side-panel" ||
        path == "/side-panel/") {
      return "panel";
    }
    return {};
  }
  if (path == "/feed" || path == "/feed/" || path == "/home" ||
      path == "/home/") {
    return "feed";
  }
  return {};
}

class Assets {
 public:
  Assets()
      : bytes_(ui::ResourceBundle::GetSharedInstance().LoadDataResourceBytes(
            IDR_MAGICAN_BROWSER_UI_ASSETS)) {
    auto metadata = base::JSONReader::ReadDict(
        ui::ResourceBundle::GetSharedInstance().GetRawDataResource(
            IDR_MAGICAN_BROWSER_UI_INDEX),
        base::JSON_PARSE_RFC);
    if (!metadata) {
      return;
    }
    if (auto* index = metadata->FindDict("assets")) {
      index_ = std::move(*index);
    }
    if (const auto* hashes = metadata->FindList("scripts")) {
      for (const auto& hash : *hashes) {
        const auto* value = hash.GetIfString();
        if (value && value->starts_with("sha256-") && value->size() == 51) {
          script_sources_ += base::StrCat({" '", *value, "'"});
        }
      }
    }
  }

  std::string_view Path(const GURL& url) const {
    std::string_view path = url.path();
    if (!path.starts_with('/')) {
      return {};
    }
    path.remove_prefix(1);
    return ResolveAssetPath(path, index_.contains(path));
  }

  scoped_refptr<base::RefCountedMemory> Read(std::string_view path) const {
    const auto* range = index_.FindList(path);
    if (!bytes_ || !range || range->size() != 2 || !(*range)[0].is_int() ||
        !(*range)[1].is_int()) {
      return nullptr;
    }
    const int offset = (*range)[0].GetInt();
    const int length = (*range)[1].GetInt();
    if (offset < 0 || length < 0) {
      return nullptr;
    }
    const base::span<const uint8_t> bytes = base::span(*bytes_);
    const size_t start = static_cast<size_t>(offset);
    const size_t count = static_cast<size_t>(length);
    if (start > bytes.size() || count > bytes.size() - start) {
      return nullptr;
    }
    return base::MakeRefCounted<base::RefCountedStaticMemory>(
        bytes.subspan(start, count));
  }

  const std::string& script_sources() const { return script_sources_; }

  std::string VersionFile() const {
    auto data = Read("magican-version.txt");
    if (!data) {
      return {};
    }
    return std::string(base::as_string_view(base::span(*data)));
  }

 private:
  scoped_refptr<base::RefCountedMemory> bytes_;
  base::DictValue index_;
  std::string script_sources_;
};

const Assets& GetAssets() {
  static const base::NoDestructor<Assets> assets;
  return *assets;
}

}  // namespace

std::string ReadPackagedUiVersion() {
  return GetAssets().VersionFile();
}

namespace {

class BrowserAppSource final : public content::URLDataSource {
 public:
  // The loader can retain this source after the profile is gone.
  explicit BrowserAppSource(content::BrowserContext* context)
      : context_(context ? context->GetWeakPtr()
                         : base::WeakPtr<content::BrowserContext>()) {}

  std::string GetSource() override {
    return base::StrCat({chrome::kPackagedMagicanUiOrigin, "/"});
  }

  void StartDataRequest(const GURL& url,
                        const content::WebContents::Getter& wc_getter,
                        GotDataCallback reply) override {
    // This marker only selects a UI mount. It confers no API or native rights.
    if (url.path() == kEverydayMagicHostProbe) {
      std::string host =
          url.has_query() ? "" : EverydayMagicHost(wc_getter.Run());
      std::move(reply).Run(
          base::MakeRefCounted<base::RefCountedString>(std::move(host)));
      return;
    }
    if (url.path() == kSidePanelAutomationProbe) {
      auto status = url.has_query()
                        ? std::nullopt
                        : SidePanelAutomationStatus(wc_getter.Run());
      if (status) {
        std::move(reply).Run(
            base::MakeRefCounted<base::RefCountedString>(std::move(*status)));
      } else {
        std::move(reply).Run(nullptr);
      }
      return;
    }
    if (url.path() == kWindowMotionProbe) {
      auto payload = ReadWindowMotion(wc_getter.Run(), url);
      std::move(reply).Run(
          payload ? base::MakeRefCounted<base::RefCountedString>(std::move(*payload))
                  : nullptr);
      return;
    }
    const auto& assets = GetAssets();
    const std::string_view path = assets.Path(url);
    auto data = path.empty() ? nullptr : assets.Read(path);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (data && theme::IsThemePickerUrl(url)) {
      auto* contents = wc_getter.Run();
      auto* session = contents ? theme::PickerSessionForContents(*contents)
                               : nullptr;
      if (session && session->Owns(*contents)) {
        // Annotate this browser-owned document before its first paint. Only
        // the outer HTML tag changes, leaving the bundled script CSP intact.
        std::string html(base::as_string_view(base::span(*data)));
        constexpr std::string_view kHtmlOpen = "<html";
        if (const auto start = html.find(kHtmlOpen);
            start != std::string::npos) {
          html.insert(start + kHtmlOpen.size(), " data-theme-picker-boot");
          data = base::MakeRefCounted<base::RefCountedString>(std::move(html));
        }
      }
    }
#endif
    std::move(reply).Run(std::move(data));
  }

  std::optional<HtmlDocument> GetHtmlDocument(const GURL& url) override {
    if (IsVibeDevPreviewFramePath(url.path())) {
      return ReadVibeDevPreviewFrame(url, context_.get());
    }
    return ReadEverydayMagicFrameDocument(url, context_.get());
  }

  std::string GetMimeType(const GURL& url) override {
    if (url.path() == kEverydayMagicHostProbe ||
        url.path() == kSidePanelAutomationProbe) {
      return "text/plain";
    }
    if (url.path() == kWindowMotionProbe) {
      return "application/json";
    }
    std::string mime;
    if (net::GetWellKnownMimeTypeFromFile(
            base::FilePath::FromUTF8Unsafe(GetAssets().Path(url)), &mime)) {
      return mime;
    }
    return "application/octet-stream";
  }

  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
  bool ShouldReplaceExistingSource() override { return false; }

  std::string GetContentSecurityPolicy(
      network::mojom::CSPDirectiveName directive) override {
    using CSP = network::mojom::CSPDirectiveName;
    switch (directive) {
      case CSP::ScriptSrc:
        return "script-src 'self' 'wasm-unsafe-eval'" +
               GetAssets().script_sources() + ";";
      case CSP::ConnectSrc:
        return base::StrCat({"connect-src 'self' ",
                             chrome::kMagicianEngineOrigin,
                             " ws://127.0.0.1:3002 http://127.0.0.1:3017;"});
      case CSP::StyleSrc:
        return "style-src 'self' 'unsafe-inline' https://fonts.googleapis.com;";
      case CSP::FontSrc:
        return "font-src 'self' data: https://fonts.gstatic.com;";
      case CSP::ImgSrc:
        return "img-src 'self' data: blob: http://127.0.0.1:3002;";
      case CSP::MediaSrc:
        return "media-src 'self' blob: http://127.0.0.1:3002;";
      case CSP::FrameSrc:
        return "frame-src 'self' blob: http://127.0.0.1:3002;";
      case CSP::WorkerSrc:
        return "worker-src 'self' blob:;";
      case CSP::DefaultSrc:
        return "default-src 'self';";
      case CSP::BaseURI:
        return "base-uri 'none';";
      case CSP::TrustedTypes:
        // Svelte creates its own policy; with no require-trusted-types-for
        // there is nothing to restrict, and an empty list would throw.
        return {};
      case CSP::RequireTrustedTypesFor:
        // The untrusted app uses Svelte's DOM renderer and has no WebUI
        // JavaScript bindings. Executable code still needs the script CSP.
        return {};
      default:
        return URLDataSource::GetContentSecurityPolicy(directive);
    }
  }

 private:
  const base::WeakPtr<content::BrowserContext> context_;
};

}  // namespace

void SetEverydayMagicPanel(content::WebContents& contents, bool is_panel) {
  if (is_panel) {
    contents.SetUserData(kEverydayMagicPanelKey,
                         std::make_unique<base::SupportsUserData::Data>());
  } else {
    contents.RemoveUserData(kEverydayMagicPanelKey);
  }
}

bool IsEverydayMagicEarDocument(const content::WebContents& contents) {
  const auto* frame = contents.GetPrimaryMainFrame();
  if (!frame || frame->IsErrorDocument()) {
    return false;
  }
  const GURL& url = frame->GetLastCommittedURL();
  return chrome::IsPackagedMagicanUiUrl(url) &&
         url.path() == kEverydayMagicEarPath && !url.has_query() &&
         (!url.has_ref() || IsEverydayMagicLoudnessRef(url.ref()));
}

bool IsEverydayMagicLoudnessRef(std::string_view ref) {
  return ref == "loudness=quiet" || ref == "loudness=graded" ||
         ref == "loudness=bold";
}

void MarkEverydayMagicSelection(content::WebContents& contents) {
  contents.SetUserData(kEverydayMagicSelectionKey,
                       std::make_unique<base::SupportsUserData::Data>());
}

bool IsEverydayMagicSelectionDocument(const content::WebContents& contents) {
  const auto* frame = contents.GetPrimaryMainFrame();
  if (!contents.GetUserData(kEverydayMagicSelectionKey) || !frame ||
      !frame->IsActive() || frame->IsErrorDocument()) {
    return false;
  }
  const auto& url = frame->GetLastCommittedURL();
  return chrome::IsPackagedMagicanUiUrl(url) &&
         url.path() == kEverydayMagicSelectionPath && !url.has_query();
}

void MaybeAddEverydayMagicSelectionThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (registry.GetNavigationHandle().GetWebContents()->GetUserData(
          kEverydayMagicSelectionKey)) {
    registry.AddThrottle(std::make_unique<SelectionNavigationThrottle>(registry));
  }
}

BrowserUI::BrowserUI(content::WebUI* web_ui)
    : ui::UntrustedWebUIController(web_ui) {
  auto* context = web_ui->GetWebContents()->GetBrowserContext();
  content::URLDataSource::Add(context,
                              std::make_unique<BrowserAppSource>(context));
}

BrowserUIConfig::BrowserUIConfig()
    : DefaultWebUIConfig(content::kChromeUIUntrustedScheme,
                         chrome::kPackagedMagicanUiHost) {}

bool BrowserUIConfig::IsWebUIEnabled(content::BrowserContext* context) {
  const auto* profile = Profile::FromBrowserContext(context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord();
}

}  // namespace magican::browser_ui
