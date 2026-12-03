// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/native_package.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <memory>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/mac/mac_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/system/sys_info.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "crypto/hash.h"

namespace magican::runtime {
namespace {

constexpr size_t kMaxSmallFileBytes = 1024 * 1024;

// binary_names_for_target and installer_name_for_target for a macOS target
// (native_runtime.rs:562-576).
constexpr std::array<std::string_view, 3> kBinaries = {
    "magician.bin", "magicutor.bin", "magic-supervisor.bin"};
constexpr char kInstaller[] = "install.sh";

bool IsRegularFile(const base::FilePath& path) {
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

bool IsDirectory(const base::FilePath& path) {
  return base::DirectoryExists(path);
}

// A YAML plain or quoted scalar, as far as MANIFEST.yaml needs.
std::optional<std::string> YamlScalar(std::string_view value) {
  if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
    std::string out;
    const std::string_view inner = value.substr(1, value.size() - 2);
    for (size_t i = 0; i < inner.size(); ++i) {
      if (inner[i] != '\\') {
        out.push_back(inner[i]);
        continue;
      }
      if (++i >= inner.size() || (inner[i] != '"' && inner[i] != '\\')) {
        return std::nullopt;
      }
      out.push_back(inner[i]);
    }
    return out;
  }
  if (value.size() >= 2 && value.front() == '\'' && value.back() == '\'') {
    std::string out = std::string(value.substr(1, value.size() - 2));
    base::ReplaceSubstringsAfterOffset(&out, 0, "''", "'");
    return out;
  }
  // A plain scalar ends at ` #`.
  const size_t comment = value.find(" #");
  return std::string(base::TrimWhitespaceASCII(
      value.substr(0,
                   comment == std::string_view::npos ? value.size() : comment),
      base::TRIM_ALL));
}

base::expected<void, std::string> RequireFiles(
    const base::FilePath& root,
    const std::vector<std::string_view>& names,
    std::string_view what) {
  for (std::string_view name : names) {
    const base::FilePath path = root.Append(name);
    if (!IsRegularFile(path)) {
      return base::unexpected(base::StrCat(
          {what, " is incomplete: ", path.value(), " is missing"}));
    }
  }
  return base::ok();
}

base::expected<void, std::string> RunPackageInstaller(
    const base::FilePath& root,
    const base::FilePath& prefix) {
  ToolOptions options;
  options.current_directory = root;
  options.new_process_group = true;
  const ToolResult result =
      RunToolWith(base::FilePath(kBashPath), PackageInstallerArgs(root, prefix),
                  kPackageInstallerTimeout, options);
  if (!result.launched) {
    return base::unexpected("Could not run the native package installer");
  }
  if (result.success()) {
    return base::ok();
  }
  std::string_view detail = FirstErrorLine(result);
  if (result.timed_out) {
    detail = "timed out after 10 minutes";
  } else if (detail.empty()) {
    detail = "unknown installer error";
  }
  return base::unexpected(
      base::StrCat({"Native package installer failed: ", detail}));
}

}  // namespace

std::optional<std::string> CargoPackageVersion(std::string_view cargo_toml) {
  bool in_package = false;
  for (std::string_view line :
       base::SplitStringPiece(cargo_toml, "\n", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    if (line.starts_with('#')) {
      continue;
    }
    if (line.starts_with('[')) {
      in_package = line == "[package]";
      continue;
    }
    if (!in_package || !line.starts_with("version")) {
      continue;
    }
    std::string_view rest = base::TrimWhitespaceASCII(
        line.substr(std::string_view("version").size()), base::TRIM_LEADING);
    if (!rest.starts_with('=')) {
      continue;  // version.workspace = true, version-foo, ...
    }
    rest = base::TrimWhitespaceASCII(rest.substr(1), base::TRIM_LEADING);
    if (!rest.starts_with('"')) {
      return std::nullopt;
    }
    rest.remove_prefix(1);
    const size_t end = rest.find('"');
    if (end == std::string_view::npos || end == 0) {
      return std::nullopt;
    }
    const std::string_view version = rest.substr(0, end);
    // A version has no escapes or control characters; refuse anything else.
    for (char c : version) {
      if (c == '\\' || base::IsAsciiControl(c)) {
        return std::nullopt;
      }
    }
    return std::string(version);
  }
  return std::nullopt;
}

std::optional<PackageManifest> ParsePackageManifest(std::string_view yaml) {
  std::optional<std::string> name, version, target, signing;
  for (std::string_view line : base::SplitStringPiece(
           yaml, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (line.ends_with('\r')) {
      line.remove_suffix(1);
    }
    if (line.empty() || line.front() == ' ' || line.front() == '\t' ||
        line.front() == '#') {
      continue;
    }
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
      return std::nullopt;
    }
    const std::string_view key = line.substr(0, colon);
    const std::string_view raw =
        base::TrimWhitespaceASCII(line.substr(colon + 1), base::TRIM_ALL);
    std::optional<std::string>* field = nullptr;
    if (key == "name") {
      field = &name;
    } else if (key == "version") {
      field = &version;
    } else if (key == "target") {
      field = &target;
    } else if (key == "signing") {
      field = &signing;
    } else {
      continue;
    }
    if (field->has_value() || raw.empty()) {
      return std::nullopt;
    }
    *field = YamlScalar(raw);
    if (!field->has_value()) {
      return std::nullopt;
    }
  }
  if (!name || !version || !target) {
    return std::nullopt;
  }
  return PackageManifest{std::move(*name), std::move(*version),
                         std::move(*target), std::move(signing)};
}

base::expected<PackageManifest, std::string> ReadPackageManifest(
    const base::FilePath& root) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath path = root.Append("MANIFEST.yaml");
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents, kMaxSmallFileBytes)) {
    return base::unexpected(base::StrCat({"Could not read ", path.value()}));
  }
  std::optional<PackageManifest> manifest = ParsePackageManifest(contents);
  if (!manifest) {
    return base::unexpected(base::StrCat({"Could not parse ", path.value()}));
  }
  return std::move(*manifest);
}

base::expected<std::string, std::string> PlatformTarget(bool arm64) {
  if (!arm64) {
    return base::unexpected(
        "Magican needs a Mac with Apple Silicon (M1 or later) on macOS 14 "
        "or newer; Intel Macs are not supported");
  }
  return base::ok(std::string("aarch64-apple-darwin"));
}

base::expected<std::string, std::string> PlatformTarget() {
#if defined(ARCH_CPU_ARM64)
  return PlatformTarget(true);
#else
  return PlatformTarget(false);
#endif
}

base::expected<void, std::string> ValidatePackageManifest(
    const PackageManifest& manifest,
    std::string_view expected_target) {
  if (manifest.name != "magician") {
    return base::unexpected(
        base::StrCat({"Native package identifies itself as '", manifest.name,
                      "', not 'magician'"}));
  }
  if (manifest.target != expected_target) {
    return base::unexpected(base::StrCat(
        {"Native package target '", manifest.target,
         "' does not match this computer (", expected_target, ")"}));
  }
  if (base::TrimWhitespaceASCII(manifest.version, base::TRIM_ALL).empty()) {
    return base::unexpected("Native package has no version");
  }
  if (manifest.signing && *manifest.signing != "none" &&
      *manifest.signing != "adhoc" && *manifest.signing != "developer-id") {
    return base::unexpected(
        base::StrCat({"Native package has an unknown signing declaration: ",
                      *manifest.signing}));
  }
  return base::ok();
}

base::expected<ChecksumEntry, std::string> ParseChecksumLine(
    std::string_view line,
    size_t line_number,
    const base::FilePath& sums_path) {
  const size_t space = line.find_first_of(" \t\v\f\r\n");
  const std::string_view digest =
      space == std::string_view::npos ? line : line.substr(0, space);
  std::string_view relative;
  if (space != std::string_view::npos) {
    relative =
        base::TrimWhitespaceASCII(line.substr(space + 1), base::TRIM_ALL);
    if (relative.starts_with('*')) {
      relative.remove_prefix(1);
    }
    if (relative.starts_with("./")) {
      relative.remove_prefix(2);
    }
  }
  const std::string number = base::NumberToString(line_number);
  if (relative.empty()) {
    return base::unexpected(
        base::StrCat({"Malformed SHA256SUMS entry on line ", number}));
  }
  if (digest.size() != 64 || !std::ranges::all_of(digest, [](char c) {
        return base::IsHexDigit(c);
      })) {
    return base::unexpected(base::StrCat({"Malformed SHA256 digest on line ",
                                          number, " of ", sums_path.value()}));
  }
  return ChecksumEntry{std::string(digest), std::string(relative)};
}

base::expected<void, std::string> VerifyPackageChecksums(
    const base::FilePath& root) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath sums = root.Append("SHA256SUMS");
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(sums, &contents, kMaxSmallFileBytes)) {
    return base::unexpected(base::StrCat({"Could not read ", sums.value()}));
  }
  const base::FilePath canonical_root = base::MakeAbsoluteFilePath(root);
  if (canonical_root.empty()) {
    return base::unexpected(
        base::StrCat({"Could not resolve package root ", root.value()}));
  }
  // str::lines(): a final newline ends the last line, and a CR before the
  // newline is dropped.
  std::vector<std::string_view> lines = base::SplitStringPiece(
      contents, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (!lines.empty() && lines.back().empty()) {
    lines.pop_back();
  }
  for (size_t index = 0; index < lines.size(); ++index) {
    std::string_view line = lines[index];
    if (line.ends_with('\r')) {
      line.remove_suffix(1);
    }
    base::expected<ChecksumEntry, std::string> entry =
        ParseChecksumLine(line, index + 1, sums);
    if (!entry.has_value()) {
      return base::unexpected(std::move(entry.error()));
    }
    const base::FilePath relative(entry->path);
    if (relative.IsAbsolute() || relative.ReferencesParent()) {
      return base::unexpected(base::StrCat(
          {"Checksum path escapes the package root: ", entry->path}));
    }
    const base::FilePath path = root.Append(relative);
    const base::FilePath canonical = base::MakeAbsoluteFilePath(path);
    if (canonical.empty()) {
      return base::unexpected(base::StrCat(
          {"Package checksum file ", path.value(), " is missing"}));
    }
    if (!canonical_root.IsParent(canonical) || !IsRegularFile(canonical)) {
      return base::unexpected(
          base::StrCat({"Checksum path is not a package file: ", entry->path}));
    }
    base::File file(canonical, base::File::FLAG_OPEN | base::File::FLAG_READ);
    std::array<uint8_t, crypto::hash::kSha256Size> digest;
    if (!crypto::hash::HashFile(crypto::hash::kSha256, &file, digest)) {
      return base::unexpected(
          base::StrCat({"Could not verify ", canonical.value()}));
    }
    if (!base::EqualsCaseInsensitiveASCII(base::HexEncode(digest),
                                          entry->digest)) {
      return base::unexpected(
          base::StrCat({"Native package checksum mismatch: ", entry->path}));
    }
  }
  return base::ok();
}

base::expected<void, std::string> ValidatePackageDir(
    const base::FilePath& root,
    const PackageManifest& manifest) {
  const base::expected<std::string, std::string> target = PlatformTarget();
  if (!target.has_value()) {
    return base::unexpected(target.error());
  }
  if (auto valid = ValidatePackageManifest(manifest, *target);
      !valid.has_value()) {
    return valid;
  }
  std::vector<std::string_view> required = {"tool-runtime-config.yaml",
                                            "MANIFEST.yaml", "SHA256SUMS"};
  required.insert(required.end(), kBinaries.begin(), kBinaries.end());
  required.push_back(kInstaller);
  if (auto present = RequireFiles(root, required, "Native package");
      !present.has_value()) {
    return present;
  }
  return VerifyPackageChecksums(root);
}

base::expected<void, std::string> ValidateInstalledDir(
    const base::FilePath& root,
    const PackageManifest& manifest) {
  const base::expected<std::string, std::string> target = PlatformTarget();
  if (!target.has_value()) {
    return base::unexpected(target.error());
  }
  if (auto valid = ValidatePackageManifest(manifest, *target);
      !valid.has_value()) {
    return valid;
  }
  std::vector<std::string_view> required = {"tool-runtime-config.yaml",
                                            "MANIFEST.yaml"};
  required.insert(required.end(), kBinaries.begin(), kBinaries.end());
  return RequireFiles(root, required, "Installed native backend");
}

HostHardware ReadHostHardware() {
  HostHardware hardware;
#if defined(ARCH_CPU_ARM64)
  hardware.arm64 = true;
#else
  hardware.arm64 = false;
#endif
  hardware.macos_major = base::mac::MacOSMajorVersion();
  hardware.memory_bytes =
      base::SysInfo::AmountOfTotalPhysicalMemory().InBytes();
  return hardware;
}

std::optional<std::string> NativeHardwareRefusal(const HostHardware& hardware) {
  if (!hardware.arm64) {
    return kNativeNeedsAppleSiliconText;
  }
  if (hardware.macos_major < 14) {
    return kNativeNeedsMacOS14Text;
  }
  if (hardware.memory_bytes < kNativeMinimumMemoryBytes) {
    return kNativeNeedsMemoryText;
  }
  return std::nullopt;
}

NativeAvailability NativeAvailabilityFor(
    const AvailabilityProbe& probe,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_dir) {
  if (std::optional<std::string> refusal =
          NativeHardwareRefusal(probe.hardware)) {
    return {std::nullopt, std::move(refusal)};
  }
  const base::expected<std::string, std::string> target =
      PlatformTarget(probe.hardware.arm64);
  if (!target.has_value()) {
    return {std::nullopt, target.error()};
  }
  if (probe.package_env && !probe.package_env->empty()) {
    const base::FilePath path(*probe.package_env);
    if (is_dir(path)) {
      return {PackageSource{PackageSourceKind::kDirectory, path}, std::nullopt};
    }
    if (is_file(path)) {
      return {std::nullopt, kArchiveNotSupported};
    }
    return {std::nullopt,
            base::StrCat({"MAGICIAN_PACKAGE points to ", path.value(),
                          ", but that package does not exist"})};
  }
  if (probe.source_dir_env) {
    const base::FilePath checkout(*probe.source_dir_env);
    if (IsCheckout(checkout, is_file)) {
      return {PackageSource{PackageSourceKind::kCheckout, checkout},
              std::nullopt};
    }
  }
  if (!probe.prefix.empty() && is_file(probe.prefix.Append("MANIFEST.yaml")) &&
      std::ranges::all_of(kBinaries, [&](std::string_view name) {
        return is_file(probe.prefix.Append(name));
      })) {
    return {PackageSource{PackageSourceKind::kInstalled, probe.prefix},
            std::nullopt};
  }
  return {std::nullopt,
          base::StrCat({"No native backend package for ", *target,
                        " is bundled. For a local development package, run "
                        "`make package-release` and launch Desktop with "
                        "MAGICIAN_PACKAGE=<package>."})};
}

NativeAvailability NativeAvailabilityNow(const base::FilePath& prefix) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  AvailabilityProbe probe;
  probe.package_env = env->GetVar("MAGICIAN_PACKAGE");
  probe.source_dir_env = env->GetVar("MAGICIAN_SOURCE_DIR");
  probe.prefix = prefix;
  probe.hardware = ReadHostHardware();
  return NativeAvailabilityFor(probe, &IsRegularFile, &IsDirectory);
}

bool IsCheckout(const base::FilePath& path,
                base::FunctionRef<bool(const base::FilePath&)> is_file) {
  return !path.empty() &&
         is_file(path.Append("magician-bin").Append("Cargo.toml")) &&
         is_file(path.Append("Makefile")) &&
         is_file(path.Append("scripts").Append("install-source-checkout.sh"));
}

bool InstallPrefixPreExists(const base::FilePath& prefix) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (prefix.empty() || !base::PathExists(prefix)) {
    return false;
  }
  if (IsRegularFile(prefix) || !base::DirectoryExists(prefix)) {
    return true;
  }
  return !base::IsDirectoryEmpty(prefix);
}

base::expected<std::pair<std::string, bool>, std::string> PackageSummary(
    const PackageSource& source,
    const base::FilePath& prefix) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  switch (source.kind) {
    case PackageSourceKind::kCheckout: {
      // Ported as is: the version comes from magician/Cargo.toml, while
      // is_checkout probes magician-bin/Cargo.toml.
      const base::FilePath cargo =
          source.path.Append("magician").Append("Cargo.toml");
      std::string contents;
      if (!base::ReadFileToStringWithMaxSize(cargo, &contents,
                                             kMaxSmallFileBytes)) {
        return base::unexpected(base::StrCat(
            {"Could not inspect source checkout: ", cargo.value()}));
      }
      std::optional<std::string> version = CargoPackageVersion(contents);
      if (!version) {
        return base::unexpected("Source checkout has no package version");
      }
      return std::make_pair(std::move(*version),
                            InstallPrefixPreExists(prefix));
    }
    case PackageSourceKind::kInstalled: {
      base::expected<PackageManifest, std::string> manifest =
          ReadPackageManifest(source.path);
      if (!manifest.has_value()) {
        return base::unexpected(std::move(manifest.error()));
      }
      if (auto valid = ValidateInstalledDir(source.path, *manifest);
          !valid.has_value()) {
        return base::unexpected(std::move(valid.error()));
      }
      return std::make_pair(std::move(manifest->version), true);
    }
    case PackageSourceKind::kDirectory: {
      base::expected<PackageManifest, std::string> manifest =
          ReadPackageManifest(source.path);
      if (!manifest.has_value()) {
        return base::unexpected(std::move(manifest.error()));
      }
      if (auto valid = ValidatePackageDir(source.path, *manifest);
          !valid.has_value()) {
        return base::unexpected(std::move(valid.error()));
      }
      return std::make_pair(std::move(manifest->version),
                            InstallPrefixPreExists(prefix));
    }
  }
  return base::unexpected("No compatible native Magican backend package");
}

bool PathStartsWith(const base::FilePath& path, const base::FilePath& base) {
  return path == base || base.IsParent(path);
}

base::expected<std::vector<std::string>, std::string> SourceInstallArgs(
    const base::FilePath& checkout,
    const base::FilePath& data_root,
    const base::FilePath& prefix) {
  if (!checkout.IsAbsolute() || !data_root.IsAbsolute() ||
      !prefix.IsAbsolute()) {
    return base::unexpected(
        "Source installation needs absolute checkout, data and prefix paths");
  }
  if (PathStartsWith(data_root, prefix) || PathStartsWith(prefix, data_root)) {
    return base::unexpected(
        "Runtime data and installed software need separate directories");
  }
  return std::vector<std::string>{
      checkout.Append("scripts").Append("install-source-checkout.sh").value(),
      "--phase",
      "prepare",
      "--data-dir",
      data_root.value(),
      "--prefix",
      prefix.value(),
      "--desktop-running"};
}

std::vector<std::string> PackageInstallerArgs(const base::FilePath& root,
                                              const base::FilePath& prefix) {
  return {root.Append(kInstaller).value(), "--yes", "--prefix", prefix.value()};
}

std::vector<std::string> SourceVerifyArgs(const base::FilePath& prefix) {
  return {prefix.Append("scripts").Append("install-verify.sh").value(),
          "--core",
          "--wait",
          "120",
          "--native-prefix",
          prefix.value()};
}

base::expected<PackageManifest, std::string> InstallPackage(
    const PackageSource& source,
    const base::FilePath& data_root,
    const base::FilePath& prefix,
    base::FunctionRef<void(base::TimeDelta elapsed)> heartbeat) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (source.kind == PackageSourceKind::kCheckout) {
    base::expected<std::vector<std::string>, std::string> args =
        SourceInstallArgs(source.path, data_root, prefix);
    if (!args.has_value()) {
      return base::unexpected(std::move(args.error()));
    }
    const base::FilePath logs = data_root.Append("logs");
    if (!base::CreateDirectory(logs)) {
      return base::unexpected("Could not prepare source build logs");
    }
    const base::FilePath log_path = logs.Append("source-install.log");
    base::File log(log_path,
                   base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
    if (!log.IsValid()) {
      return base::unexpected("Could not open source build log");
    }
    ToolOptions options;
    options.current_directory = source.path;
    const ToolResult result = RunLoggedTool(
        base::FilePath(kBashPath), *args, kSourceInstallTimeout, options,
        log.GetPlatformFile(), kSourceHeartbeat, heartbeat);
    if (!result.launched) {
      return base::unexpected("Could not start source installation");
    }
    if (result.timed_out) {
      return base::unexpected(base::StrCat(
          {"Source installation timed out; see ", log_path.value()}));
    }
    if (result.exit_code != 0) {
      return base::unexpected(
          base::StrCat({"Source installation failed; see ", log_path.value()}));
    }
    base::expected<PackageManifest, std::string> manifest =
        ReadPackageManifest(prefix);
    if (!manifest.has_value()) {
      return manifest;
    }
    if (auto valid = ValidateInstalledDir(prefix, *manifest);
        !valid.has_value()) {
      return base::unexpected(std::move(valid.error()));
    }
    return manifest;
  }
  base::expected<PackageManifest, std::string> manifest =
      ReadPackageManifest(source.path);
  if (!manifest.has_value()) {
    return manifest;
  }
  const base::expected<void, std::string> valid =
      source.kind == PackageSourceKind::kDirectory
          ? ValidatePackageDir(source.path, *manifest)
          : ValidateInstalledDir(source.path, *manifest);
  if (!valid.has_value()) {
    return base::unexpected(valid.error());
  }
  if (source.path != prefix) {
    if (auto installed = RunPackageInstaller(source.path, prefix);
        !installed.has_value()) {
      return base::unexpected(std::move(installed.error()));
    }
  }
  return manifest;
}

}  // namespace magican::runtime
