// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/cua_driver_setup.h"

#include <stdio.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/mac/mac_util.h"
#include "base/process/process_handle.h"
#include "base/process/process_iterator.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"
#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/common/magican_ui_origin.h"
#include "crypto/hash.h"

namespace magican::settings_ui {
namespace {

// Same release as Magician's setup_catalog.yaml. GitHub release asset digest
// pins the native archive itself. Nothing in web content chooses this pin.
constexpr char kVersion[] = "0.28.2";
constexpr char kArchiveUrl[] =
    "https://github.com/trycua/cua/releases/download/cua-driver-rs-v0.28.2/"
    "cua-driver-rs-0.28.2-darwin-universal.tar.gz";
constexpr char kArchiveSha256[] =
    "e273181b26709c88b1d809474deb3c592b4efae3530b11d76318f1887fc3fbb1";
constexpr int64_t kArchiveBytes = 70078129;
constexpr char kExtractedApp[] =
    "cua-driver-rs-0.28.2-darwin-universal/CuaDriver.app";
constexpr char kExecutable[] = "Contents/MacOS/cua-driver";
constexpr char kSigningRequirement[] =
    "identifier \"com.trycua.driver\" and anchor apple generic and "
    "certificate 1[field.1.2.840.113635.100.6.2.6] and "
    "certificate leaf[field.1.2.840.113635.100.6.1.13] and "
    "certificate leaf[subject.OU] = YCK386LBJ7";
constexpr char kChangedSession[] = "The selected Magican session changed.";

runtime::ToolOptions LocalTools() {
  runtime::ToolOptions options;
  options.new_process_group = true;
  options.clear_environment = true;
  options.environment.emplace("HOME", base::GetHomeDir().value());
  options.environment.emplace("PATH", "/usr/bin:/bin:/usr/sbin:/sbin");
  return options;
}

bool MatchesArchive(const base::FilePath& archive) {
  base::File file(archive, base::File::FLAG_OPEN | base::File::FLAG_READ);
  std::array<uint8_t, crypto::hash::kSha256Size> digest;
  return file.GetLength() == kArchiveBytes &&
         crypto::hash::HashFile(crypto::hash::kSha256, &file, digest) &&
         base::HexEncodeLower(digest) == kArchiveSha256;
}

bool IsSignedDriver(const base::FilePath& app,
                    const runtime::ToolOptions& options) {
  if (base::MakeAbsoluteFilePath(app) != app) {
    return false;
  }
  const auto executable = app.AppendASCII(kExecutable);
  base::File::Info info;
  if (base::MakeAbsoluteFilePath(executable) != executable ||
      !base::GetFileInfo(executable, &info) || info.is_directory) {
    return false;
  }
  return runtime::RunToolWith(
             base::FilePath("/usr/bin/codesign"),
             {"--verify", "--deep", "--strict", "-R", kSigningRequirement,
              app.value()},
             base::Seconds(20), options)
      .success();
}

bool IsPinnedDriver(const base::FilePath& app,
                    const runtime::ToolOptions& options) {
  if (!IsSignedDriver(app, options)) {
    return false;
  }
  const auto version = runtime::RunToolWith(
      base::FilePath("/usr/libexec/PlistBuddy"),
      {"-c", "Print :CFBundleShortVersionString",
       app.AppendASCII("Contents/Info.plist").value()},
      base::Seconds(5), options);
  return version.success() &&
         base::TrimWhitespaceASCII(version.out, base::TRIM_ALL) == kVersion;
}

bool RegisterDriver(const base::FilePath& app,
                    const runtime::ToolOptions& options) {
  constexpr char kRegister[] =
      "/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/"
      "LaunchServices.framework/Versions/A/Support/lsregister";
  return runtime::RunToolWith(base::FilePath(kRegister), {"-f", app.value()},
                              base::Seconds(15), options)
      .success();
}

base::expected<base::ScopedFD, std::string> AcquireSetupLease(
    const apps_owner::StateDirectory& directory) {
  auto lease = directory.AcquireCuaIoLease(
      base::TimeTicks::Now() + base::Seconds(1), /*wake_fd=*/-1);
  if (!lease) {
    return base::unexpected("Computer use is busy. Try again once it finishes.");
  }
  const auto fence = apps_owner::ReadCuaFence(directory);
  if (!fence.has_value() ||
      (*fence && (!apps_owner::CuaDaemonExited(**fence) ||
                  !apps_owner::ClearCuaFence(directory)))) {
    return base::unexpected("Prior computer-use work is still settling.");
  }
  return std::move(*lease);
}

base::expected<base::ScopedFD, std::string> AcquireSetupLease() {
  auto directory = apps_owner::OpenDesktopCuaCoordination();
  if (!directory) {
    return base::unexpected("Desktop computer-use coordination is unavailable.");
  }
  return AcquireSetupLease(*directory);
}

struct DriverConnection {
  base::ScopedFD socket;
  apps_owner::CuaDaemonGeneration generation;
};

std::optional<DriverConnection> ConnectRunningDriver(
    const base::FilePath& executable,
    const runtime::ToolOptions& tools,
    base::TimeTicks deadline) {
  const auto remaining = deadline - base::TimeTicks::Now();
  if (!remaining.is_positive()) {
    return std::nullopt;
  }
  const auto status = runtime::RunToolWith(
      executable, {"status"}, std::min(remaining, base::Seconds(5)), tools);
  if (!status.success()) {
    return std::nullopt;
  }
  for (const auto line : base::SplitStringPiece(
           status.out, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    constexpr std::string_view kSocketField = "socket: ";
    if (!line.starts_with(kSocketField)) {
      continue;
    }
    const base::FilePath path(line.substr(kSocketField.size()));
    if (!path.IsAbsolute() || path.ReferencesParent()) {
      return std::nullopt;
    }
    auto socket = apps_owner::ConnectCuaDaemon(path, deadline, -1);
    const auto generation =
        socket.is_valid() ? apps_owner::IdentifyCuaDaemon(socket.get(), path)
                          : std::nullopt;
    if (!generation ||
        base::GetProcessExecutablePath(generation->pid) != executable) {
      return std::nullopt;
    }
    return DriverConnection{std::move(socket), *generation};
  }
  return std::nullopt;
}

base::expected<CuaDriverPermissions, std::string> ReadDriverPermissions(
    const DriverConnection& driver) {
  const auto reply = apps_owner::ExchangeCuaRequest(
      driver.socket.get(),
      base::DictValue()
          .Set("method", "call")
          .Set("name", "check_permissions")
          .Set("args", base::DictValue().Set("prompt", false)),
      16 * 1024, base::TimeTicks::Now() + base::Seconds(5), -1);
  const auto* result = reply && reply->FindBool("ok").value_or(false)
                           ? reply->FindDict("result")
                           : nullptr;
  const auto* report = result ? result->FindDict("structuredContent") : nullptr;
  const auto* source = report ? report->FindDict("source") : nullptr;
  const auto* attribution = source ? source->FindString("attribution") : nullptr;
  if (!attribution || *attribution != "driver-daemon") {
    return base::unexpected(
        "Could not verify access from the signed CuaDriver app.");
  }
  const auto accessibility = report->FindBool("accessibility");
  const auto screen = report->FindBool("screen_recording");
  if (!accessibility || !screen) {
    return base::unexpected("CuaDriver did not report both macOS permissions.");
  }
  return CuaDriverPermissions{*accessibility, *screen};
}

base::expected<CuaDriverPermissions, std::string> RestartPinnedDriver(
    base::FunctionRef<bool()> session_current) {
  auto directory = apps_owner::OpenDesktopCuaCoordination();
  if (!directory) {
    return base::unexpected("Desktop computer-use coordination is unavailable.");
  }
  auto lease = AcquireSetupLease(*directory);
  if (!lease) {
    return base::unexpected(lease.error());
  }
  const base::FilePath app("/Applications/CuaDriver.app");
  const auto executable = app.AppendASCII(kExecutable);
  const auto tools = LocalTools();
  if (!IsPinnedDriver(app, tools)) {
    return base::unexpected("Install the pinned CuaDriver before restarting.");
  }
  auto old = ConnectRunningDriver(executable, tools,
                                  base::TimeTicks::Now() + base::Seconds(5));
  if (!old || !session_current()) {
    return base::unexpected("Could not authenticate the running CuaDriver.");
  }
  old->socket.reset();
  const auto& generation = old->generation;
  if (!apps_owner::RecordCuaFence(*directory, generation) ||
      !apps_owner::StopFencedCuaDaemon(
          generation, base::TimeTicks::Now() + base::Seconds(5), -1) ||
      !apps_owner::ClearCuaFence(*directory)) {
    return base::unexpected("CuaDriver has not finished stopping.");
  }
  const auto launch = os::BrowserAccessibilityControl().SharedDriverCommand();
  if (!launch || !IsPinnedDriver(app, tools) || !session_current()) {
    return base::unexpected("Could not reopen the pinned CuaDriver.");
  }
  const auto started = runtime::RunToolWith(
      launch->argv.GetProgram(), launch->argv.GetArgs(), launch->timeout, tools);
  if (!started.success()) {
    return base::unexpected("Could not reopen the pinned CuaDriver.");
  }
  const auto deadline = base::TimeTicks::Now() + base::Seconds(8);
  while (base::TimeTicks::Now() < deadline) {
    const auto current = ConnectRunningDriver(executable, tools, deadline);
    if (current && current->generation != generation) {
      if (!IsPinnedDriver(app, tools) || !session_current()) {
        return base::unexpected(kChangedSession);
      }
      auto result = ReadDriverPermissions(*current);
      if (!session_current()) {
        return base::unexpected(kChangedSession);
      }
      return result;
    }
    base::PlatformThread::Sleep(base::Milliseconds(100));
  }
  return base::unexpected("Could not verify the restarted CuaDriver.");
}

}  // namespace

bool ControlPolicyHasSeparateAppGrants() {
  return base::mac::MacOSVersion() >= 27'03'00;
}

bool IsPackagedCuaDriverEngine(const GURL& engine) {
  return engine == GURL(chrome::kMagicianEngineOrigin);
}

bool PackagedCuaDriverSession::Matches(
    const PackagedCuaDriverSession& current) const {
  return current.route_revision == route_revision &&
         current.custody.record() == custody.record() &&
         current.custody.bearer() == custody.bearer();
}

std::optional<PackagedCuaDriverSession> ReadPackagedCuaDriverSession(
    const startup::CustodyOwner& owner,
    const startup::CustodyTicket& ticket,
    const GURL& selected_engine,
    base::FunctionRef<std::optional<edge::SelectedEngineRoute>()> read_route,
    base::FunctionRef<
        base::expected<startup::CustodySession, startup::CustodyResult>(
            const startup::CustodyOwner&,
            const GURL&)> read_custody) {
  if (!ticket.current() || !IsPackagedCuaDriverEngine(selected_engine)) {
    return std::nullopt;
  }
  const auto route = read_route();
  if (!route || route->url != selected_engine) {
    return std::nullopt;
  }
  auto custody = read_custody(owner, selected_engine);
  if (!custody.has_value()) {
    return std::nullopt;
  }
  const auto current = read_route();
  if (!current || current->revision != route->revision ||
      current->url != selected_engine || !ticket.current()) {
    return std::nullopt;
  }
  return PackagedCuaDriverSession{route->revision, std::move(*custody)};
}

base::expected<void, std::string> InstallPinnedCuaDriver(
    base::FunctionRef<bool()> session_current) {
  const base::FilePath applications("/Applications");
  const auto installed = applications.AppendASCII("CuaDriver.app");
  const auto tools = LocalTools();
  if (IsPinnedDriver(installed, tools)) {
    if (!session_current()) {
      return base::unexpected(kChangedSession);
    }
    return base::ok();
  }

  base::ScopedTempDir download;
  if (!download.CreateUniqueTempDir()) {
    return base::unexpected("Could not prepare a private download folder.");
  }
  const auto archive = download.GetPath().AppendASCII("cua-driver.tar.gz");
  const auto fetch = runtime::RunToolWith(
      base::FilePath("/usr/bin/curl"),
      {"-q", "--fail", "--silent", "--show-error", "--location", "--proto",
       "=https", "--proto-redir", "=https", "--max-redirs", "5",
       "--connect-timeout", "15", "--max-time", "180", "--max-filesize",
       base::NumberToString(kArchiveBytes), "--output", archive.value(),
       kArchiveUrl},
      base::Seconds(185), tools);
  if (!fetch.success() || !MatchesArchive(archive)) {
    return base::unexpected("Could not download and verify the pinned CuaDriver release.");
  }

  const auto unpack = runtime::RunToolWith(
      base::FilePath("/usr/bin/tar"),
      {"-xzf", archive.value(), "-C", download.GetPath().value(), kExtractedApp},
      base::Seconds(60), tools);
  const auto extracted = base::MakeAbsoluteFilePath(
      download.GetPath().AppendASCII(kExtractedApp));
  if (!unpack.success() || extracted.empty() ||
      !IsPinnedDriver(extracted, tools)) {
    return base::unexpected("The downloaded CuaDriver bundle did not pass verification.");
  }

  auto lease = AcquireSetupLease();
  if (!lease) {
    return base::unexpected(lease.error());
  }
  if (IsPinnedDriver(installed, tools)) {
    if (!session_current()) {
      return base::unexpected(kChangedSession);
    }
    return base::ok();
  }
  const bool replacing = base::PathExists(installed) || base::IsLink(installed);
  if (replacing && !IsSignedDriver(installed, tools)) {
    return base::unexpected("An unrecognized app occupies CuaDriver.app in Applications.");
  }
  base::ScopedTempDir staging;
  if (!staging.CreateUniqueTempDirUnderPath(applications)) {
    return base::unexpected("This macOS account cannot write to Applications.");
  }
  const auto staged = staging.GetPath().AppendASCII("CuaDriver.app");
  if (!runtime::RunToolWith(base::FilePath("/usr/bin/ditto"),
                            {extracted.value(), staged.value()},
                            base::Seconds(60), tools)
           .success() ||
      !IsPinnedDriver(staged, tools)) {
    return base::unexpected("Could not stage the verified CuaDriver bundle.");
  }
  if (base::NamedProcessIterator("cua-driver", nullptr).NextProcessEntry()) {
    return base::unexpected("Quit the running CuaDriver before replacing it.");
  }
  if (!session_current()) {
    return base::unexpected(kChangedSession);
  }

  // Stage on the destination volume so a previous version is always kept
  // intact until LaunchServices accepts the replacement.
  if (renamex_np(staged.value().c_str(), installed.value().c_str(),
                 replacing ? RENAME_SWAP : RENAME_EXCL) != 0) {
    return base::unexpected("Could not install CuaDriver in Applications.");
  }
  const bool registered = RegisterDriver(installed, tools);
  if (!registered || !session_current()) {
    if (renamex_np(installed.value().c_str(), staged.value().c_str(),
                   replacing ? RENAME_SWAP : RENAME_EXCL) != 0) {
      // Retain both copies for recovery if the atomic rollback fails.
      std::ignore = staging.Take();
      return base::unexpected(
          "Could not roll back CuaDriver. The staged copy was kept.");
    }
    if (replacing) {
      RegisterDriver(installed, tools);
    }
    return base::unexpected(registered
                                ? kChangedSession
                                : "Could not register CuaDriver with macOS. "
                                  "The install was rolled back.");
  }
  return base::ok();
}

base::expected<CuaDriverPermissions, std::string> CheckCuaDriverPermissions(
    bool request_grant,
    base::FunctionRef<bool()> session_current) {
  const base::FilePath app("/Applications/CuaDriver.app");
  const auto tools = LocalTools();
  auto lease = AcquireSetupLease();
  if (!lease) {
    return base::unexpected(lease.error());
  }
  if (!IsPinnedDriver(app, tools)) {
    return base::unexpected("Install the pinned CuaDriver before checking access.");
  }
  if (!session_current()) {
    return base::unexpected(kChangedSession);
  }
  const auto executable = app.AppendASCII(kExecutable);
  if (request_grant) {
    const auto grant = runtime::RunToolWith(executable, {"permissions", "grant"},
                                            base::Minutes(5), tools);
    if (!grant.success()) {
      return base::unexpected(
          "macOS did not confirm the CuaDriver grant. Finish the prompts and check access again.");
    }
  }
  if (!session_current() || !IsPinnedDriver(app, tools)) {
    return base::unexpected("The selected session or installed CuaDriver changed.");
  }
  const auto driver = ConnectRunningDriver(
      executable, tools, base::TimeTicks::Now() + base::Seconds(5));
  if (!driver) {
    return base::unexpected(
        "Could not verify access from the signed CuaDriver app.");
  }
  auto permissions = ReadDriverPermissions(*driver);
  if (!session_current()) {
    return base::unexpected(kChangedSession);
  }
  return permissions;
}

base::expected<CuaDriverPermissions, std::string>
CheckPackagedCuaDriverPermissions(
    const startup::CustodyOwner& owner,
    const startup::CustodyTicket& ticket,
    bool restart) {
  const auto selected = edge::ReadSelectedSettingsEngine();
  const auto session = selected
                           ? ReadPackagedCuaDriverSession(owner, ticket, *selected)
                           : std::nullopt;
  if (!session) {
    return base::unexpected("Sign in to the selected server in Magican Browser.");
  }
  const auto same_session = [&] {
    const auto current = ReadPackagedCuaDriverSession(owner, ticket, *selected);
    return current && session->Matches(*current);
  };
  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(base::Seconds(3));
  const auto scope = startup::VerifyCustodySession(session->custody, *transport);
  if (!scope || !same_session()) {
    return base::unexpected("The selected server did not confirm your session.");
  }
  const auto session_current = [&] {
    return same_session() &&
           startup::VerifyCustodySession(session->custody, *transport) == scope &&
           same_session();
  };
  return restart ? RestartPinnedDriver(session_current)
                 : CheckCuaDriverPermissions(/*request_grant=*/false,
                                              session_current);
}

}  // namespace magican::settings_ui
