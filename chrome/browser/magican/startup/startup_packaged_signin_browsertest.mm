// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import <Security/Security.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/scoped_environment_variable_override.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/thread_pool.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/scoped_run_loop_timeout.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac_test_support.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/startup_types.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/content_features.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/http/http_status_code.h"
#include "net/test/embedded_test_server/controllable_http_response.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

using AcquisitionState = StartupSession::AcquisitionState;
using net::test_server::BasicHttpResponse;
using net::test_server::ControllableHttpResponse;
using net::test_server::HttpRequest;
using net::test_server::HttpResponse;

constexpr char kLoginPath[] = "/api/magician/v2/auth/login";
constexpr char kSessionPath[] = "/api/magician/v2/auth/session";
constexpr char kReadinessPath[] = "/api/magician/v2/startup";
constexpr char kSnapshotPath[] = "/api/magician/v2/startup/snapshot";
constexpr char kEmSettingsPath[] = "/api/magician/v2/magic/settings";
constexpr char kEmStreamPath[] = "/api/magician/v2/magic/stream";
constexpr char kEmOn[] = R"({"enabled":true,"set_by":"owner"})";
constexpr char kPrincipal[] = "signin-test-user";
constexpr char kWorkspace[] = "signin-test-workspace";
constexpr char kPassword[] = "test-password";
constexpr char kBearer[] = "mag_abcdefghijklmnopqrstuvwxyz0123456789ABCDEFG";
constexpr char kProjectionTitle[] = "Card from the packaged sign-in test";
constexpr char kProjectionRevision[] = "signin-test-revision";

bool HasHeader(const HttpRequest& request,
               std::string_view name,
               std::string_view value) {
  auto it = request.headers.find(name);
  return it != request.headers.end() && it->second == value;
}

std::unique_ptr<BasicHttpResponse> JsonResponse(net::HttpStatusCode status,
                                                std::string content) {
  auto response = std::make_unique<BasicHttpResponse>();
  response->set_code(status);
  response->set_content_type("application/json");
  response->set_content(std::move(content));
  return response;
}

base::DictValue TestScope() {
  return base::DictValue()
      .Set("principal", kPrincipal)
      .Set("workspace", kWorkspace);
}

std::unique_ptr<HttpResponse> AnswerEngine(const HttpRequest& request) {
  if (request.relative_url == kLoginPath &&
      request.method == net::test_server::METHOD_POST) {
    const auto body =
        base::JSONReader::ReadDict(request.content, base::JSON_PARSE_RFC);
    const auto* username = body ? body->FindString("username") : nullptr;
    const auto* password = body ? body->FindString("password") : nullptr;
    if (!username || *username != kPrincipal || !password ||
        *password != kPassword) {
      return JsonResponse(net::HTTP_BAD_REQUEST, "{}");
    }
    return JsonResponse(
        net::HTTP_CREATED,
        *base::WriteJson(TestScope()
                             .Set("token", kBearer)
                             .Set("token_type", "Bearer")
                             .Set("expires_at", "2099-01-01T00:00:00Z")));
  }
  if (request.relative_url == kSessionPath &&
      request.method == net::test_server::METHOD_GET) {
    if (!HasHeader(request, "Authorization",
                   std::string("Bearer ") + kBearer)) {
      return JsonResponse(net::HTTP_UNAUTHORIZED, "{}");
    }
    return JsonResponse(net::HTTP_OK, *base::WriteJson(TestScope()));
  }
  if (request.relative_url == kReadinessPath &&
      request.method == net::test_server::METHOD_GET) {
    return JsonResponse(
        net::HTTP_OK,
        R"({"protocol":{"min":1,"max":1},"capabilities":{"api":true}})");
  }
  return nullptr;
}

// The production WebUI controller and origin are used. Serve inert documents
// so this native integration test can run in Dev builds without staged
// unified-ui assets and without Svelte independently redirecting the tab.
class PackagedTestDocuments : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL& url,
                        const content::WebContents::Getter& wc_getter,
                        GotDataCallback reply) override {
    if (url.path() != "/login" && url.path() != "/feed" &&
        url.path() != "/work" && url.path() != "/setup" &&
        url.path() != "/search" && url.path() != "/notifiers") {
      std::move(reply).Run(nullptr);
      return;
    }
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Packaged sign-in</title>"));
  }

  std::string GetMimeType(const GURL& url) override { return "text/html"; }

  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

// The file Keychain is created and removed via the legacy file APIs. Browser
// workers use the regular SecItem calls with an explicit Keychain selection.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
class TemporaryKeychain {
 public:
  ~TemporaryKeychain() {
    if (keychain_) {
      credential::SetKeychainForTesting(nullptr);
      EXPECT_EQ(errSecSuccess, SecKeychainDelete(keychain_.get()));
    }
  }

  void Create(const base::FilePath& path) {
    constexpr char kTestKeychainPassword[] = "packaged-sign-in-test";
    ASSERT_EQ(errSecSuccess,
              SecKeychainCreate(
                  path.value().c_str(), sizeof(kTestKeychainPassword) - 1,
                  kTestKeychainPassword, /*promptUser=*/false,
                  /*initialAccess=*/nullptr, keychain_.InitializeInto()));
    ASSERT_EQ(
        errSecSuccess,
        SecKeychainUnlock(keychain_.get(), sizeof(kTestKeychainPassword) - 1,
                          kTestKeychainPassword, /*usePassword=*/true));
    credential::SetKeychainForTesting(keychain_.get());
  }

 private:
  base::apple::ScopedCFTypeRef<SecKeychainRef> keychain_;
};
#pragma clang diagnostic pop

class PackagedSignInBrowserTest : public InProcessBrowserTest {
 public:
  PackagedSignInBrowserTest() {
    feature_list_.InitWithFeatures({chrome::features::kMagicanEverydayMagic,
                                    chrome::features::kMagicanWorkspaces},
                                   {::features::kInitialWebUI});
  }

 protected:
  void SetUp() override {
    ASSERT_TRUE(state_.CreateUniqueTempDir());
    // Enrollment opens paths without following symlinks. On macOS the
    // temporary directory may have been returned under the /var alias.
    const auto root = base::MakeAbsoluteFilePath(state_.GetPath());
    ASSERT_FALSE(root.empty());
    test_home_.emplace("HOME", root.value());
    runtime_root_.emplace("MAGICIAN_ROOT_DIR",
                          root.AppendASCII("notes").value());
    run_dir_.emplace("MAGICIAN_RUN_DIR", root.AppendASCII("run").value());
    manage_runtime_.emplace("MAGICIAN_DESKTOP_MANAGE_RUNTIME", "0");
    ASSERT_TRUE(base::CreateDirectory(root.AppendASCII("notes")));
    const auto config = settings::ConfigPathForHome(root, "macos");
    ASSERT_TRUE(base::CreateDirectory(config.DirName()));
    ASSERT_TRUE(base::WriteFile(
        config, "[general]\nmanage_runtime_stack = false\n"
                "[network]\nengine_base_url = \"http://127.0.0.1:3002\"\n"));
    // The packaged route pins this port. Reserve it before browser startup so
    // the test cannot send requests to a running Magician process.
    ASSERT_TRUE(embedded_test_server()->InitializeAndListen(
        chrome::kMagicianEnginePort))
        << "Packaged test needs loopback port 3002";
    ASSERT_NO_FATAL_FAILURE(
        keychain_.Create(root.AppendASCII("packaged-signin.keychain")));
    InProcessBrowserTest::SetUp();
  }

  void SetUpOnMainThread() override {
    content::URLDataSource::Add(browser()->GetProfile(),
                                std::make_unique<PackagedTestDocuments>());
    // The listener reserves one fixed port. Exercise both exchanges in a
    // single test so parallel browser test workers cannot contend for it.
    for (auto& snapshot : snapshots_) {
      snapshot = std::make_unique<ControllableHttpResponse>(
          embedded_test_server(), kSnapshotPath);
    }
    for (auto& settings : em_settings_) {
      settings = std::make_unique<ControllableHttpResponse>(
          embedded_test_server(), kEmSettingsPath);
    }
    for (auto& stream : em_streams_) {
      stream = std::make_unique<ControllableHttpResponse>(
          embedded_test_server(), kEmStreamPath);
    }
    embedded_test_server()->RegisterRequestHandler(
        base::BindRepeating(&AnswerEngine));
    embedded_test_server()->StartAcceptingConnections();
  }

  uintptr_t profile_key() {
    return reinterpret_cast<uintptr_t>(browser()->GetProfile());
  }

  AcquisitionState acquisition_state() {
    return GetStartupSession().acquisition_state(profile_key());
  }

  void SignIn() {
    auto* login = browser()->GetTabStripModel()->GetActiveWebContents();
    const auto packaged = GURL(chrome::kPackagedMagicanUiOrigin);
    ASSERT_TRUE(content::NavigateToURL(login, packaged.Resolve("/login")));
    ASSERT_EQ(packaged.Resolve("/login"),
              login->GetPrimaryMainFrame()->GetLastCommittedURL());
    ASSERT_EQ(true, content::EvalJs(login, R"(
      new Promise(resolve => {
        function ready() {
          if (typeof window.magicanHost?.engineSignIn !== 'function') return;
          window.removeEventListener('magicanhostready', ready);
          resolve(true);
        }
        window.addEventListener('magicanhostready', ready);
        ready();
      });
    )",
                                    content::EXECUTE_SCRIPT_NO_USER_GESTURE));
    // EvalJs supplies a user gesture for this separate call. The browser
    // consumes that activation before sending the native login request.
    ASSERT_EQ(
        201, content::EvalJs(
                 login, content::JsReplace(R"(
      (async () => {
        const response = await window.magicanHost.engineSignIn({
          username: $1, password: $2, workspace: $3,
        });
        return response.ok ? response.status : response.error;
      })();
    )",
                                           kPrincipal, kPassword, kWorkspace)));
  }

  ControllableHttpResponse& snapshot(size_t index) {
    return *snapshots_[index];
  }

  void AttachFeedAndWaitForSnapshot(ControllableHttpResponse& snapshot) {
    auto* tabs = browser()->GetTabStripModel();
    const auto feed = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/feed");
    ASSERT_TRUE(AddTabAtIndex(tabs->count(), feed, ui::PAGE_TRANSITION_TYPED));
    ASSERT_EQ(feed, tabs->GetActiveWebContents()
                        ->GetPrimaryMainFrame()
                        ->GetLastCommittedURL());
    ASSERT_TRUE(base::test::RunUntil([&] {
      return snapshot.has_received_request() ||
             acquisition_state() == AcquisitionState::kSignIn ||
             acquisition_state() == AcquisitionState::kSignInAgain ||
             acquisition_state() == AcquisitionState::kRetry;
    }));
    ASSERT_TRUE(snapshot.has_received_request())
        << "Feed did not send an authenticated snapshot request";
    snapshot.WaitForRequest();
    ASSERT_EQ(AcquisitionState::kConnecting, acquisition_state());
  }

  void SendGrant(ControllableHttpResponse& snapshot) {
    const auto& request = *snapshot.http_request();
    EXPECT_EQ(net::test_server::METHOD_POST, request.method);
    EXPECT_TRUE(
        HasHeader(request, "Authorization", std::string("Bearer ") + kBearer));
    EXPECT_TRUE(HasHeader(request, "X-Magican-Feed-First", "3"));
    auto envelope =
        base::JSONReader::ReadDict(request.content, base::JSON_PARSE_RFC);
    ASSERT_TRUE(envelope);
    ASSERT_TRUE(envelope->FindInt("browserEpoch"));
    ASSERT_TRUE(envelope->FindString("profileNonce"));
    ASSERT_TRUE(envelope->FindString("processNonce"));
    ASSERT_TRUE(envelope->FindString("keyId"));

    base::ListValue feed;
    feed.Append(base::DictValue()
                    .Set("id", "signin-test-card")
                    .Set("title", kProjectionTitle)
                    .Set("status", "open"));
    const auto projection =
        base::WriteJson(base::DictValue()
                            .Set("schema", kProjectionSchema)
                            .Set("revision", kProjectionRevision)
                            .Set("feed", std::move(feed))
                            .Set("drops", base::ListValue())
                            .Set("conversations", base::ListValue())
                            .Set("crew", base::ListValue()));
    ASSERT_TRUE(projection);
    // The browser authenticates the envelope through the local session and
    // validates the projection digest, epoch, nonces and sealing key ID.
    const auto expiry = base::Time::Now() + base::Hours(1);
    const auto expiry_seconds = (expiry - base::Time::UnixEpoch()).InSeconds();
    envelope->Set("schema", kProjectionSchema)
        .Set("scope", TestScope())
        .Set("bootId", "signin-test-boot")
        .Set("installId", "signin-test-install")
        .Set("sessionGeneration", "signin-test-generation")
        .Set("expiresAtUnix", static_cast<double>(expiry_seconds))
        .Set("engineKeyId", std::string(64, 'a'))
        .Set("mac", std::string(64, 'b'))
        .Set("digest", DigestHex(*projection))
        .Set("projectionJson", *projection);
    const auto body =
        base::WriteJson(base::DictValue().Set("grant", std::move(*envelope)));
    ASSERT_TRUE(body);
    snapshot.Send(net::HTTP_OK, "application/json", *body);
    snapshot.Done();
  }

  void ConfirmNativeCapture(size_t index) {
    // Wait for recovery well below the periodic settings refresh interval.
    base::test::ScopedRunLoopTimeout timeout(FROM_HERE, base::Seconds(15));
    auto* service = em::EmProfileService::Get(browser()->GetProfile());
    ASSERT_TRUE(service);
    auto& settings = *em_settings_[index];
    settings.WaitForRequest();
    EXPECT_TRUE(HasHeader(*settings.http_request(), "Authorization",
                          std::string("Bearer ") + kBearer));
    EXPECT_FALSE(service->CaptureEnabled());
    settings.Send(net::HTTP_OK, "application/json", kEmOn);
    settings.Done();

    auto& stream = *em_streams_[index];
    stream.WaitForRequest();
    EXPECT_TRUE(HasHeader(*stream.http_request(), "Authorization",
                          std::string("Bearer ") + kBearer));
    EXPECT_FALSE(service->CaptureEnabled());
    stream.Send(net::HTTP_OK, "text/event-stream",
                std::string("event: em_state\ndata: ") + kEmOn + "\n\n");
    ASSERT_TRUE(
        base::test::RunUntil([&] { return service->CaptureEnabled(); }));
  }

  void CloseCaptureStream(size_t index) { em_streams_[index]->Done(); }

 private:
  base::test::ScopedFeatureList feature_list_;
  base::ScopedTempDir state_;
  std::optional<base::ScopedEnvironmentVariableOverride> test_home_;
  std::optional<base::ScopedEnvironmentVariableOverride> runtime_root_;
  std::optional<base::ScopedEnvironmentVariableOverride> run_dir_;
  std::optional<base::ScopedEnvironmentVariableOverride> manage_runtime_;
  TemporaryKeychain keychain_;
  std::array<std::unique_ptr<ControllableHttpResponse>, 2> snapshots_;
  std::array<std::unique_ptr<ControllableHttpResponse>, 2> em_settings_;
  std::array<std::unique_ptr<ControllableHttpResponse>, 2> em_streams_;
};

IN_PROC_BROWSER_TEST_F(PackagedSignInBrowserTest,
                       CreatedSessionUnlocksFeedAndClosedFeedSettles) {
  ASSERT_NO_FATAL_FAILURE(SignIn());
  ASSERT_NO_FATAL_FAILURE(AttachFeedAndWaitForSnapshot(snapshot(0)));
  ASSERT_NO_FATAL_FAILURE(SendGrant(snapshot(0)));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return acquisition_state() != AcquisitionState::kConnecting; }));
  EXPECT_EQ(AcquisitionState::kIdle, acquisition_state());
  const Scope expected{kPrincipal, kWorkspace};
  ASSERT_EQ(expected, GetStartupSession().VerifiedScope(profile_key()));

  // The test Keychain only has the packaged profile's session. Closing the
  // first stream models an engine restart with the browser still open.
  ASSERT_NO_FATAL_FAILURE(ConfirmNativeCapture(0));
  CloseCaptureStream(0);
  ASSERT_NO_FATAL_FAILURE(ConfirmNativeCapture(1));

  auto* feed = browser()->GetTabStripModel()->GetActiveWebContents();
  EXPECT_EQ(kProjectionTitle, content::EvalJs(feed, R"(
    window.magicanHost.feedFirst.read()?.saved?.projection.feed[0]?.title;
  )"));
  EXPECT_EQ(true,
            content::EvalJs(feed, content::JsReplace(R"(
    const {authority} = window.magicanHost.feedFirst.read();
    window.magicanHost.feedFirst.allowsSaved(authority, $1);
  )",
                                                     kProjectionRevision)));

  // A new native sign-in retires the first grant. Hold the resulting
  // acquisition in flight, destroy its Feed document, and only then release the
  // reply.
  ASSERT_NO_FATAL_FAILURE(SignIn());
  ASSERT_FALSE(GetStartupSession().VerifiedScope(profile_key()));
  EXPECT_FALSE(
      em::EmProfileService::Get(browser()->GetProfile())->CaptureEnabled());
  ASSERT_NO_FATAL_FAILURE(AttachFeedAndWaitForSnapshot(snapshot(1)));

  auto* tabs = browser()->GetTabStripModel();
  content::WebContentsDestroyedWatcher closed(tabs->GetActiveWebContents());
  tabs->CloseWebContentsAt(tabs->active_index(), TabCloseTypes::CLOSE_NONE);
  closed.Wait();
  ASSERT_NO_FATAL_FAILURE(SendGrant(snapshot(1)));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return acquisition_state() != AcquisitionState::kConnecting;
  })) << "Closing the Feed left its profile connecting";
  EXPECT_EQ(AcquisitionState::kRetry, acquisition_state());
  EXPECT_FALSE(GetStartupSession().VerifiedScope(profile_key()));

  auto* work = tabs->GetActiveWebContents();
  const GURL work_url = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/work");
  ASSERT_TRUE(content::NavigateToURL(work, work_url));
  auto* other_window = CreateBrowser(browser()->GetProfile());
  ASSERT_TRUE(other_window);
  EXPECT_TRUE(BrowserInitState::CanTransferMagicanAppTab(browser(),
                                                         other_window, *work));
  auto* other_init = BrowserInitState::From(other_window);
  ASSERT_TRUE(other_init);
  ASSERT_TRUE(other_init->RestoreImportedMagicanWorkspace(
      {kPrincipal, kWorkspace, "personal", "2026-12-14T00:00:00Z"}));
  EXPECT_FALSE(BrowserInitState::CanTransferMagicanAppTab(browser(),
                                                          other_window, *work));
  EXPECT_FALSE(BrowserInitState::CanTransferMagicanAppTab(other_window,
                                                          browser(), *work));
  EXPECT_FALSE(
      BrowserInitState::CanTransferMagicanAppTab(other_window, nullptr, *work));
  EXPECT_TRUE(BrowserInitState::CanTransferMagicanAppTab(other_window,
                                                         other_window, *work));
  constexpr char kReadAuthority[] = R"JS(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (!host?.workspaceIdentity) return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply =>
          resolve([reply.ok, reply.required, reply.bound,
                   typeof host.workspaceFetch, typeof host.credentialStatus].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    });
  )JS";
  EXPECT_EQ("true,false,false,undefined,undefined",
            content::EvalJs(work, kReadAuthority));

  const GURL ordinary("about:blank");
  ASSERT_TRUE(content::NavigateToURL(work, ordinary));
  ASSERT_EQ(ordinary, work->GetLastCommittedURL());
  ASSERT_TRUE(work->GetController().CanGoBack());
  EXPECT_FALSE(BrowserInitState::CanTransferMagicanAppTab(browser(),
                                                          other_window, *work));
  auto* another_personal = CreateBrowser(browser()->GetProfile());
  ASSERT_TRUE(another_personal);
  EXPECT_TRUE(BrowserInitState::CanTransferMagicanAppTab(
      browser(), another_personal, *work));

  const GURL setup_url = work_url.Resolve("/setup?mode=managed");
  ASSERT_TRUE(content::NavigateToURL(work, setup_url));
  EXPECT_EQ("true,false,false,undefined,undefined",
            content::EvalJs(work, kReadAuthority));
  EXPECT_EQ("function",
            content::EvalJs(work, "typeof window.magicanHost.openSetupWindow"));

  // A saved reference is inert. The next committed document can see that it
  // requires an independent workspace session, but receives no credential.
  auto* init = BrowserInitState::From(browser());
  ASSERT_TRUE(init);
  ASSERT_TRUE(init->RestoreImportedMagicanWorkspace(
      {kPrincipal, kWorkspace, "personal", "2026-12-14T00:00:00Z"}));
  ASSERT_TRUE(content::NavigateToURL(work, work_url.Resolve("/setup?mode=mine")));
  EXPECT_EQ("true,true,false,undefined,undefined",
            content::EvalJs(work, kReadAuthority));
  ASSERT_TRUE(
      content::NavigateToURL(work, work_url.Resolve("/work?restored=1")));
  EXPECT_EQ("true,true,false,function,function",
            content::EvalJs(work, kReadAuthority));
  EXPECT_EQ(false, content::EvalJs(work, R"JS(
    Promise.all([
      window.magicanHost.workspaceFetch({
        method: 'GET', path: '/api/magician/v2/auth/session'
      }),
      window.magicanHost.credentialStatus()
    ]).then(replies => replies.some(reply => reply.ok))
  )JS"));

  // A full-page Search tab is not the browser-owned panel search host. It
  // still needs its window's workspace authority and scoped request bridge.
  ASSERT_TRUE(content::NavigateToURL(work, work_url.Resolve("/search")));
  EXPECT_EQ("true,true,false,function,function",
            content::EvalJs(work, kReadAuthority));
  EXPECT_EQ("undefined",
            content::EvalJs(
                work, "typeof window.magicanHost.selectSearchConversation"));
}

class PackagedHostedWorkspaceBrowserTest : public InProcessBrowserTest {
 public:
  PackagedHostedWorkspaceBrowserTest() {
    features_.InitWithFeatures({chrome::features::kMagicanWorkspaces},
                               {::features::kInitialWebUI});
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(PackagedHostedWorkspaceBrowserTest,
                       HostedProductRequiresANativeWorkspaceOwner) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<PackagedTestDocuments>());
  const GURL url = GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/notifiers");
  auto contents = content::WebContents::Create(
      content::WebContents::CreateParams(browser()->GetProfile()));
  RegisterWorkspaceHostedView(*contents, *browser());

  constexpr char kBridgeShape[] = R"JS(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (!host?.workspaceIdentity) return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(identity => resolve([
          identity.ok, identity.required, identity.bound,
          typeof host.workspaceFetch, typeof host.workspacePairedProductRead,
          typeof host.workspacePairedProductCreateChat,
          typeof host.credentialStatus
        ].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    })
  )JS";
  constexpr char kPersonalShape[] =
      "true,false,false,undefined,undefined,undefined,undefined";
  auto* tab = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(tab, url));
  EXPECT_EQ(kPersonalShape, content::EvalJs(tab, kBridgeShape));
  ASSERT_TRUE(content::NavigateToURL(contents.get(), url));
  EXPECT_EQ(kPersonalShape, content::EvalJs(contents.get(), kBridgeShape));

  // The existing Personal document cannot grow a new bridge. A new native
  // document admits the read-only shape, but a restore hint cannot dispatch.
  ASSERT_TRUE(
      BrowserInitState::From(browser())->RestoreImportedMagicanWorkspace(
          {kPrincipal, kWorkspace, "personal", "2026-12-14T00:00:00Z"}));
  EXPECT_EQ("undefined",
            content::EvalJs(contents.get(),
                            "typeof window.magicanHost.workspaceFetch"));
  ASSERT_TRUE(content::NavigateToURL(contents.get(), GURL("about:blank")));
  ASSERT_TRUE(content::NavigateToURL(contents.get(), url));
  EXPECT_EQ("true,true,false,function,function,undefined,undefined",
            content::EvalJs(contents.get(), kBridgeShape));
  EXPECT_EQ(false, content::EvalJs(contents.get(), R"JS(
    window.magicanHost.workspaceFetch({
      method: 'GET', path: '/api/magician/v2/auth/session'
    }).then(reply => reply.ok)
  )JS"));
  // A read accepted before detach must see retirement before its worker
  // can dispatch. Hold that dispatch point until the native detach is done.
  auto live = base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
  auto retirement = ObserveWorkspaceHostedViewRetirement(
      *contents,
      base::BindRepeating(
          [](scoped_refptr<CustodyLiveness> live) { live->data.store(false); },
          live));
  base::WaitableEvent dispatch;
  base::test::TestFuture<bool> can_dispatch;
  ASSERT_TRUE(base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
      base::BindOnce(
          [](scoped_refptr<CustodyLiveness> live,
             base::WaitableEvent* dispatch) {
            dispatch->Wait();
            return live->data.load();
          },
          live, base::Unretained(&dispatch)),
      can_dispatch.GetCallback()));
  UnregisterWorkspaceHostedView(*contents);
  dispatch.Signal();
  EXPECT_FALSE(can_dispatch.Get());
  EXPECT_EQ(false, content::EvalJs(contents.get(), R"JS(
    window.magicanHost.workspaceIdentity().then(reply => reply.ok)
  )JS"));

  // A new registration, including one for the same owner, needs a new commit.
  RegisterWorkspaceHostedView(*contents, *browser());
  EXPECT_EQ(false, content::EvalJs(contents.get(), R"JS(
    window.magicanHost.workspaceIdentity().then(reply => reply.ok)
  )JS"));
}

class PackagedWorkspaceIdentityBrowserTest : public InProcessBrowserTest {
 public:
  PackagedWorkspaceIdentityBrowserTest() {
    feature_list_.InitWithFeatures(
        {}, {chrome::features::kMagicanWorkspaces, ::features::kInitialWebUI});
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

IN_PROC_BROWSER_TEST_F(PackagedWorkspaceIdentityBrowserTest,
                       PersonalIdentityWithWorkspacesDisabled) {
  content::URLDataSource::Add(browser()->GetProfile(),
                              std::make_unique<PackagedTestDocuments>());
  auto* tab = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(
      tab, GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/work")));
  EXPECT_EQ("true,false,false,undefined,undefined", content::EvalJs(tab, R"(
    new Promise(resolve => {
      function read() {
        const host = window.magicanHost;
        if (!host?.workspaceIdentity) return;
        removeEventListener('magicanhostready', read);
        host.workspaceIdentity().then(reply =>
          resolve([reply.ok, reply.required, reply.bound,
                   typeof host.workspaceFetch, typeof host.workspaceMetadataChanged].join(',')));
      }
      addEventListener('magicanhostready', read);
      read();
    });
  )"));
}

}  // namespace
}  // namespace magican::startup
