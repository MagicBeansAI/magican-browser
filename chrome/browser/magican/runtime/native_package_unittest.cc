// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/native_package.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "build/build_config.h"
#include "crypto/hash.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kManifest[] =
    "name: magician\n"
    "version: 0.1.92\n"
    "target: aarch64-apple-darwin\n"
    "built_at: 2026-12-01T10:00:00Z\n"
    "commit: abc\n"
    "components:\n"
    "  magician: 0.1.92\n"
    "  magicutor: 0.1.5\n"
    "signing: adhoc\n";
// sha256("abc").
constexpr char kAbcDigest[] =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

std::string Sha256Hex(std::string_view data) {
  return base::HexEncode(crypto::hash::Sha256(data));
}

// Self r1 of slice 3, Important: the real magician/Cargo.toml has headers
// the settings parser cannot read; only [package].version matters.
TEST(MagicanNativePackage, ReadsTheCargoPackageVersion) {
  EXPECT_EQ(CargoPackageVersion(
                "[package]\nname = \"magician\"\nversion = \"0.8.44\"\n"
                "edition = \"2021\"\n\n"
                "[target.'cfg(target_os = \"macos\")'.dependencies]\n"
                "objc2 = \"0.5\"\n"),
            "0.8.44");
  // The first [package] version only; other tables' versions are ignored.
  EXPECT_EQ(CargoPackageVersion("[dependencies]\nversion = \"9\"\n"
                                "[package]\n  version  =  \"1.2.3\" # c\n"),
            "1.2.3");
  EXPECT_FALSE(CargoPackageVersion("[package]\nname = \"x\"\n"));
  EXPECT_FALSE(CargoPackageVersion("[package]\nversion.workspace = true\n"));
  EXPECT_FALSE(CargoPackageVersion("[package]\nversion = 3\n"));
  EXPECT_FALSE(CargoPackageVersion("[package]\nversion = \"\"\n"));
  EXPECT_FALSE(CargoPackageVersion("[package]\nversion = \"1\\n\"\n"));
  EXPECT_FALSE(CargoPackageVersion("version = \"1.0\"\n"));
}

TEST(MagicanNativePackage, ParsesTheReleaseManifest) {
  const std::optional<PackageManifest> manifest =
      ParsePackageManifest(kManifest);
  ASSERT_TRUE(manifest.has_value());
  EXPECT_EQ(manifest->name, "magician");
  EXPECT_EQ(manifest->version, "0.1.92");
  EXPECT_EQ(manifest->target, "aarch64-apple-darwin");
  EXPECT_EQ(manifest->signing, "adhoc");

  const auto quoted = ParsePackageManifest(
      "name: \"magician\"\nversion: '1.0'\ntarget: t # note\r\n");
  ASSERT_TRUE(quoted.has_value());
  EXPECT_EQ(quoted->name, "magician");
  EXPECT_EQ(quoted->version, "1.0");
  EXPECT_EQ(quoted->target, "t");
  EXPECT_FALSE(quoted->signing.has_value());

  EXPECT_FALSE(ParsePackageManifest("name: magician\nversion: 1\n"));
  EXPECT_FALSE(
      ParsePackageManifest("name: a\nname: b\nversion: 1\ntarget: t\n"));
}

TEST(MagicanNativePackage, ValidatesTheManifest) {
  EXPECT_EQ(PlatformTarget(true).value(), "aarch64-apple-darwin");
  EXPECT_FALSE(PlatformTarget(false).has_value());
  PackageManifest manifest{"magician", "1.0", "aarch64-apple-darwin",
                           std::nullopt};
  EXPECT_TRUE(
      ValidatePackageManifest(manifest, "aarch64-apple-darwin").has_value());
  manifest.signing = "developer-id";
  EXPECT_TRUE(
      ValidatePackageManifest(manifest, "aarch64-apple-darwin").has_value());
  manifest.signing = "local";
  EXPECT_EQ(ValidatePackageManifest(manifest, "aarch64-apple-darwin").error(),
            "Native package has an unknown signing declaration: local");
  manifest.signing.reset();
  manifest.target = "x86_64-unknown-linux-gnu";
  EXPECT_EQ(ValidatePackageManifest(manifest, "aarch64-apple-darwin").error(),
            "Native package target 'x86_64-unknown-linux-gnu' does not match "
            "this computer (aarch64-apple-darwin)");
  manifest.target = "aarch64-apple-darwin";
  manifest.name = "other";
  EXPECT_EQ(ValidatePackageManifest(manifest, "aarch64-apple-darwin").error(),
            "Native package identifies itself as 'other', not 'magician'");
  manifest.name = "magician";
  manifest.version = " ";
  EXPECT_EQ(ValidatePackageManifest(manifest, "aarch64-apple-darwin").error(),
            "Native package has no version");
}

TEST(MagicanNativePackage, ParsesChecksumLines) {
  const base::FilePath sums("/pkg/SHA256SUMS");
  const auto entry =
      ParseChecksumLine(base::StrCat({kAbcDigest, "  ./bin/a"}), 1, sums);
  ASSERT_TRUE(entry.has_value());
  EXPECT_EQ(entry->digest, kAbcDigest);
  EXPECT_EQ(entry->path, "bin/a");
  EXPECT_EQ(ParseChecksumLine(base::StrCat({kAbcDigest, " *a"}), 1, sums)->path,
            "a");
  EXPECT_EQ(ParseChecksumLine(kAbcDigest, 3, sums).error(),
            "Malformed SHA256SUMS entry on line 3");
  EXPECT_EQ(ParseChecksumLine("abc  a", 2, sums).error(),
            "Malformed SHA256 digest on line 2 of /pkg/SHA256SUMS");
}

TEST(MagicanNativePackage, VerifiesChecksumsInsideThePackage) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath root = dir.GetPath().AppendASCII("pkg");
  ASSERT_TRUE(base::CreateDirectory(root.AppendASCII("bin")));
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("bin/a"), "abc"));
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("SHA256SUMS"),
                              base::StrCat({kAbcDigest, "  ./bin/a\n"})));
  EXPECT_TRUE(VerifyPackageChecksums(root).has_value());

  ASSERT_TRUE(base::WriteFile(root.AppendASCII("bin/a"), "abd"));
  EXPECT_EQ(VerifyPackageChecksums(root).error(),
            "Native package checksum mismatch: bin/a");

  ASSERT_TRUE(base::WriteFile(dir.GetPath().AppendASCII("outside"), "abc"));
  ASSERT_TRUE(base::CreateSymbolicLink(dir.GetPath().AppendASCII("outside"),
                                       root.AppendASCII("link")));
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("SHA256SUMS"),
                              base::StrCat({kAbcDigest, "  link\n"})));
  EXPECT_EQ(VerifyPackageChecksums(root).error(),
            "Checksum path is not a package file: link");

  ASSERT_TRUE(base::WriteFile(root.AppendASCII("SHA256SUMS"),
                              base::StrCat({kAbcDigest, "  ../outside\n"})));
  EXPECT_EQ(VerifyPackageChecksums(root).error(),
            "Checksum path escapes the package root: ../outside");

  // A blank line is malformed, as str::lines() gives Tauri an empty entry.
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("SHA256SUMS"), "\n"));
  EXPECT_EQ(VerifyPackageChecksums(root).error(),
            "Malformed SHA256SUMS entry on line 1");
}

TEST(MagicanNativePackage, AvailabilityOrder) {
  std::set<std::string> files;
  std::set<std::string> dirs;
  auto is_file = [&files](const base::FilePath& p) {
    return files.contains(p.value());
  };
  auto is_dir = [&dirs](const base::FilePath& p) {
    return dirs.contains(p.value());
  };
  AvailabilityProbe probe;
  probe.prefix = base::FilePath("/Users/a/.magician");

  probe.hardware.arm64 = false;
  EXPECT_FALSE(NativeAvailabilityFor(probe, is_file, is_dir).source);
  probe.hardware.arm64 = true;

  NativeAvailability none = NativeAvailabilityFor(probe, is_file, is_dir);
  EXPECT_FALSE(none.source);
  EXPECT_EQ(none.reason,
            "No native backend package for aarch64-apple-darwin is bundled. "
            "For a local development package, run `make package-release` and "
            "launch Desktop with MAGICIAN_PACKAGE=<package>.");

  files = {"/Users/a/.magician/MANIFEST.yaml",
           "/Users/a/.magician/magician.bin",
           "/Users/a/.magician/magicutor.bin",
           "/Users/a/.magician/magic-supervisor.bin"};
  NativeAvailability installed = NativeAvailabilityFor(probe, is_file, is_dir);
  ASSERT_TRUE(installed.source);
  EXPECT_EQ(installed.source->kind, PackageSourceKind::kInstalled);

  probe.source_dir_env = "/src/magician";
  files.insert("/src/magician/magician-bin/Cargo.toml");
  files.insert("/src/magician/Makefile");
  files.insert("/src/magician/scripts/install-source-checkout.sh");
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).source->kind,
            PackageSourceKind::kCheckout);

  probe.package_env = "/pkg/magician-aarch64-apple-darwin.tar.gz";
  files.insert(*probe.package_env);
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).reason,
            kArchiveNotSupported);
  probe.package_env = "/pkg/dir";
  dirs.insert("/pkg/dir");
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).source->kind,
            PackageSourceKind::kDirectory);
  probe.package_env = "/pkg/gone";
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).reason,
            "MAGICIAN_PACKAGE points to /pkg/gone, but that package does not "
            "exist");
}

// The hardware gate (C2 F-3): install-source-checkout.sh's three refusals,
// in its order, before any package lookup.
TEST(MagicanNativePackage, HardwareGate) {
  HostHardware hardware;
  hardware.arm64 = true;
  hardware.macos_major = 14;
  hardware.memory_bytes = 17179869184ull;
  EXPECT_EQ(NativeHardwareRefusal(hardware), std::nullopt);

  hardware.memory_bytes = 17179869184ull - 1;
  EXPECT_EQ(NativeHardwareRefusal(hardware),
            "Local setup requires at least 16 GB of memory");
  hardware.memory_bytes = 8ull * 1024 * 1024 * 1024;
  EXPECT_EQ(NativeHardwareRefusal(hardware), kNativeNeedsMemoryText);
  hardware.memory_bytes = 64ull * 1024 * 1024 * 1024;
  EXPECT_EQ(NativeHardwareRefusal(hardware), std::nullopt);

  hardware.macos_major = 13;
  EXPECT_EQ(NativeHardwareRefusal(hardware),
            "Source installation needs macOS 14 or newer");
  hardware.macos_major = 26;
  EXPECT_EQ(NativeHardwareRefusal(hardware), std::nullopt);

  hardware.arm64 = false;
  EXPECT_EQ(NativeHardwareRefusal(hardware),
            "Source installation supports Apple Silicon Macs on macOS 14 or "
            "newer");
  // The architecture is checked first, as the script does.
  hardware.macos_major = 13;
  hardware.memory_bytes = 0;
  EXPECT_EQ(NativeHardwareRefusal(hardware), kNativeNeedsAppleSiliconText);
  hardware.arm64 = true;
  EXPECT_EQ(NativeHardwareRefusal(hardware), kNativeNeedsMacOS14Text);
}

// A refused Mac has no native source, whatever is installed or named, and
// the refusal is the availability's reason (the Run page's
// unavailable_reason and the apply/approve error).
TEST(MagicanNativePackage, HardwareGateBeforeAnySource) {
  std::set<std::string> files = {
      "/Users/a/.magician/MANIFEST.yaml",
      "/Users/a/.magician/magician.bin",
      "/Users/a/.magician/magicutor.bin",
      "/Users/a/.magician/magic-supervisor.bin",
      "/src/magician/magician-bin/Cargo.toml",
      "/src/magician/Makefile",
      "/src/magician/scripts/install-source-checkout.sh"};
  std::set<std::string> dirs = {"/pkg/dir"};
  auto is_file = [&files](const base::FilePath& p) {
    return files.contains(p.value());
  };
  auto is_dir = [&dirs](const base::FilePath& p) {
    return dirs.contains(p.value());
  };
  AvailabilityProbe probe;
  probe.prefix = base::FilePath("/Users/a/.magician");
  probe.source_dir_env = "/src/magician";
  ASSERT_TRUE(NativeAvailabilityFor(probe, is_file, is_dir).source);

  probe.hardware.memory_bytes = kNativeMinimumMemoryBytes - 1;
  NativeAvailability small = NativeAvailabilityFor(probe, is_file, is_dir);
  EXPECT_FALSE(small.source);
  EXPECT_EQ(small.reason, kNativeNeedsMemoryText);
  probe.hardware.memory_bytes = kNativeMinimumMemoryBytes;
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).source->kind,
            PackageSourceKind::kCheckout);

  probe.hardware.macos_major = 13;
  EXPECT_EQ(NativeAvailabilityFor(probe, is_file, is_dir).reason,
            kNativeNeedsMacOS14Text);
  probe.hardware.macos_major = 14;

  probe.hardware.arm64 = false;
  probe.package_env = "/pkg/dir";
  NativeAvailability intel = NativeAvailabilityFor(probe, is_file, is_dir);
  EXPECT_FALSE(intel.source);
  EXPECT_EQ(intel.reason, kNativeNeedsAppleSiliconText);
}

TEST(MagicanNativePackage, InstallerArguments) {
  EXPECT_EQ(
      SourceInstallArgs(base::FilePath("/src"), base::FilePath("/Users/a/N"),
                        base::FilePath("/Users/a/.magician"))
          .value(),
      (std::vector<std::string>{"/src/scripts/install-source-checkout.sh",
                                "--phase", "prepare", "--data-dir",
                                "/Users/a/N", "--prefix", "/Users/a/.magician",
                                "--desktop-running"}));
  EXPECT_EQ(SourceInstallArgs(base::FilePath("src"), base::FilePath("/n"),
                              base::FilePath("/p"))
                .error(),
            "Source installation needs absolute checkout, data and prefix "
            "paths");
  EXPECT_EQ(SourceInstallArgs(base::FilePath("/src"), base::FilePath("/n"),
                              base::FilePath("/n/software"))
                .error(),
            "Runtime data and installed software need separate directories");
  EXPECT_EQ(SourceInstallArgs(base::FilePath("/src"), base::FilePath("/n"),
                              base::FilePath("/n"))
                .error(),
            "Runtime data and installed software need separate directories");
  EXPECT_EQ(
      PackageInstallerArgs(base::FilePath("/pkg"), base::FilePath("/p")),
      (std::vector<std::string>{"/pkg/install.sh", "--yes", "--prefix", "/p"}));
  EXPECT_EQ(
      SourceVerifyArgs(base::FilePath("/p")),
      (std::vector<std::string>{"/p/scripts/install-verify.sh", "--core",
                                "--wait", "120", "--native-prefix", "/p"}));
  EXPECT_FALSE(PathStartsWith(base::FilePath("/n2"), base::FilePath("/n")));
}

TEST(MagicanNativePackage, CheckoutVersionAndPrefixState) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath checkout = dir.GetPath().AppendASCII("src");
  ASSERT_TRUE(base::CreateDirectory(checkout.AppendASCII("magician")));
  ASSERT_TRUE(
      base::WriteFile(checkout.AppendASCII("magician/Cargo.toml"),
                      "[package]\nname = \"magician\"\nversion = \"0.1.92\"\n"
                      "[dependencies]\nserde = { version = \"1\", features = "
                      "[\"derive\"] }\n"));
  const base::FilePath prefix = dir.GetPath().AppendASCII("prefix");
  auto summary = PackageSummary(
      PackageSource{PackageSourceKind::kCheckout, checkout}, prefix);
  ASSERT_TRUE(summary.has_value()) << summary.error();
  EXPECT_EQ(summary->first, "0.1.92");
  EXPECT_FALSE(summary->second);

  ASSERT_TRUE(base::CreateDirectory(prefix));
  EXPECT_FALSE(InstallPrefixPreExists(prefix));
  ASSERT_TRUE(base::WriteFile(prefix.AppendASCII("x"), ""));
  EXPECT_TRUE(InstallPrefixPreExists(prefix));
  EXPECT_FALSE(InstallPrefixPreExists(base::FilePath()));
}

#if defined(ARCH_CPU_ARM64)
// A package directory is verified, then its install.sh runs from the
// package with --yes --prefix.
TEST(MagicanNativePackage, InstallsAVerifiedPackageDirectory) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath root = dir.GetPath().AppendASCII("pkg");
  const base::FilePath prefix = dir.GetPath().AppendASCII("prefix");
  ASSERT_TRUE(base::CreateDirectory(root));
  const std::vector<std::pair<std::string, std::string>> files = {
      {"MANIFEST.yaml", kManifest},
      {"tool-runtime-config.yaml", "x: 1\n"},
      {"magician.bin", "m"},
      {"magicutor.bin", "u"},
      {"magic-supervisor.bin", "s"},
      {"install.sh", "mkdir -p \"$3\" && pwd -P > \"$3/installed\"\n"},
  };
  std::string sums;
  for (const auto& [name, contents] : files) {
    ASSERT_TRUE(base::WriteFile(root.AppendASCII(name), contents));
    base::StrAppend(&sums, {Sha256Hex(contents), "  ./", name, "\n"});
  }
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("SHA256SUMS"), sums));

  int beats = 0;
  const auto manifest = InstallPackage(
      PackageSource{PackageSourceKind::kDirectory, root}, dir.GetPath(), prefix,
      [&beats](base::TimeDelta) { ++beats; });
  ASSERT_TRUE(manifest.has_value()) << manifest.error();
  EXPECT_EQ(manifest->version, "0.1.92");
  EXPECT_EQ(beats, 0);
  std::string ran_in;
  ASSERT_TRUE(base::ReadFileToString(prefix.AppendASCII("installed"), &ran_in));
  EXPECT_EQ(ran_in, base::MakeAbsoluteFilePath(root).value() + "\n");

  // A changed binary fails the checksums before the installer runs.
  ASSERT_TRUE(base::DeleteFile(prefix.AppendASCII("installed")));
  ASSERT_TRUE(base::WriteFile(root.AppendASCII("magician.bin"), "changed"));
  EXPECT_EQ(InstallPackage(PackageSource{PackageSourceKind::kDirectory, root},
                           dir.GetPath(), prefix, [](base::TimeDelta) {})
                .error(),
            "Native package checksum mismatch: magician.bin");
  EXPECT_FALSE(base::PathExists(prefix.AppendASCII("installed")));
}
#endif  // defined(ARCH_CPU_ARM64)

}  // namespace
}  // namespace magican::runtime
