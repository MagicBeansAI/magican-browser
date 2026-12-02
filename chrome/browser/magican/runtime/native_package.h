// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_PACKAGE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_PACKAGE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"

// The native backend package: where it comes from, its checks and its
// installers (native_runtime.rs:19-363,403-673). The artifact contract is
// `make package-release` (scripts/package-release.sh).
namespace magican::runtime {

// PackageManifest (native_runtime.rs:25-32).
struct PackageManifest {
  std::string name;
  std::string version;
  std::string target;
  std::optional<std::string> signing;
};

// The flat MANIFEST.yaml package-release.sh writes (:234-245,260): top-level
// `key: value` lines, values plain or quoted. Indented lines (the
// `components` map) and comments are skipped. nullopt without a name,
// version or target, where serde_yaml fails the missing fields.
std::optional<PackageManifest> ParsePackageManifest(std::string_view yaml);

// read_package_manifest (native_runtime.rs:485-491). Blocking.
base::expected<PackageManifest, std::string> ReadPackageManifest(
    const base::FilePath& root);

// platform_target (native_runtime.rs:107-121) on macOS.
base::expected<std::string, std::string> PlatformTarget(bool arm64);
base::expected<std::string, std::string> PlatformTarget();

// validate_package_manifest (native_runtime.rs:493-520).
base::expected<void, std::string> ValidatePackageManifest(
    const PackageManifest& manifest,
    std::string_view expected_target);

// One SHA256SUMS line (native_runtime.rs:584-610): the digest and the path
// inside the package. `line_number` counts from 1.
struct ChecksumEntry {
  std::string digest;
  std::string path;
};
base::expected<ChecksumEntry, std::string> ParseChecksumLine(
    std::string_view line,
    size_t line_number,
    const base::FilePath& sums_path);

// verify_package_checksums (native_runtime.rs:578-645). Blocking.
base::expected<void, std::string> VerifyPackageChecksums(
    const base::FilePath& root);

// validate_package_dir and validate_installed_dir (native_runtime.rs:522-
// 552). Blocking.
base::expected<void, std::string> ValidatePackageDir(
    const base::FilePath& root,
    const PackageManifest& manifest);
base::expected<void, std::string> ValidateInstalledDir(
    const base::FilePath& root,
    const PackageManifest& manifest);

// PackageSource (native_runtime.rs:34-51).
enum class PackageSourceKind { kDirectory, kInstalled, kCheckout };
struct PackageSource {
  PackageSourceKind kind = PackageSourceKind::kDirectory;
  base::FilePath path;
};

// Availability (native_runtime.rs:53-63).
struct NativeAvailability {
  std::optional<PackageSource> source;
  std::optional<std::string> reason;
};

// The browser cannot unpack a .tar.gz package (native_runtime.rs:430-483).
inline constexpr char kArchiveNotSupported[] =
    "Magican Browser cannot unpack a native package archive yet. Set "
    "MAGICIAN_PACKAGE to the unpacked package directory.";

// The native install's hardware gate (C2 F-3), as upstream Magician's
// install-source-checkout.sh (wt/remote-sync-v1 :57-65) and Desktop's
// local_setup_supported (setup.rs:81-83) refuse: Apple Silicon, macOS 14 or
// newer, and at least 16 GiB of physical memory. Checked before approval,
// so the Run page shows the refusal rather than failing mid-prepare. The
// texts are the script's, word for word.
inline constexpr char kNativeNeedsAppleSiliconText[] =
    "Source installation supports Apple Silicon Macs on macOS 14 or newer";
inline constexpr char kNativeNeedsMacOS14Text[] =
    "Source installation needs macOS 14 or newer";
inline constexpr char kNativeNeedsMemoryText[] =
    "Local setup requires at least 16 GB of memory";
// hw.memsize's floor, 17179869184 bytes (the script's `-ge 17179869184`).
inline constexpr uint64_t kNativeMinimumMemoryBytes =
    16ull * 1024 * 1024 * 1024;

// What the gate reads of this Mac. The defaults pass it, so a test probe
// that does not set them keeps the native install available.
struct HostHardware {
  bool arm64 = true;
  int macos_major = 14;
  uint64_t memory_bytes = kNativeMinimumMemoryBytes;
};
// This Mac's: ARCH_CPU_ARM64, base::mac::MacOSMajorVersion() and
// base::SysInfo::AmountOfTotalPhysicalMemory() (hw.memsize).
HostHardware ReadHostHardware();

// nullopt when `hardware` passes the gate, else the script's refusal, in
// its order: the architecture, then macOS, then memory.
std::optional<std::string> NativeHardwareRefusal(const HostHardware& hardware);

// What availability reads, injected for tests.
struct AvailabilityProbe {
  std::optional<std::string> package_env;
  std::optional<std::string> source_dir_env;
  base::FilePath prefix;
  HostHardware hardware;
};

// availability (native_runtime.rs:123-198) without Tauri's bundled
// `native-backend` resource, which the browser does not ship: the hardware
// gate (NativeHardwareRefusal), then MAGICIAN_PACKAGE (a directory; an
// archive is refused), then a source checkout named by MAGICIAN_SOURCE_DIR,
// then the installed prefix. The gate covers every native source, as
// Desktop's require_local_setup covers the whole native placement; the
// container placements never read it.
NativeAvailability NativeAvailabilityFor(
    const AvailabilityProbe& probe,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_dir);
NativeAvailability NativeAvailabilityNow(const base::FilePath& prefix);

// source_install::is_checkout (magician-components source_install.rs:78-82).
bool IsCheckout(const base::FilePath& path,
                base::FunctionRef<bool(const base::FilePath&)> is_file);

// install_prefix_pre_exists (native_runtime.rs:79-90). Blocking.
bool InstallPrefixPreExists(const base::FilePath& prefix);

// The `version` of Cargo.toml's [package] table, as a plain basic string.
// A narrow line reader, not a TOML parser: magician/Cargo.toml has headers
// like [target.'cfg(target_os = "macos")'.dependencies] that the settings
// parser cannot read, which made every source-checkout setup fail (self r1,
// Important). nullopt when the table or a plain quoted version is missing.
std::optional<std::string> CargoPackageVersion(std::string_view cargo_toml);

// package_summary (native_runtime.rs:235-265): the version, and whether an
// existing native backend is replaced. Blocking.
base::expected<std::pair<std::string, bool>, std::string> PackageSummary(
    const PackageSource& source,
    const base::FilePath& prefix);

// Path::starts_with: `path` is `base` or below it.
bool PathStartsWith(const base::FilePath& path, const base::FilePath& base);

// SourceInstall::new's checks and arguments (source_install.rs:31-76), run
// by /bin/bash with the `prepare` stage and --desktop-running, as
// prepare_source_install does (native_runtime.rs:298-304).
base::expected<std::vector<std::string>, std::string> SourceInstallArgs(
    const base::FilePath& checkout,
    const base::FilePath& data_root,
    const base::FilePath& prefix);

// run_package_installer's argv for /bin/bash (native_runtime.rs:648-657).
std::vector<std::string> PackageInstallerArgs(const base::FilePath& root,
                                              const base::FilePath& prefix);

// The source verifier's argv for /bin/bash (setup.rs:921-928).
std::vector<std::string> SourceVerifyArgs(const base::FilePath& prefix);

// Tauri runs bash from PATH. The browser runs the system binary.
inline constexpr char kBashPath[] = "/bin/bash";

// prepare_source_install's limit (native_runtime.rs:349). The package
// installer and the verifier have none in Tauri.
inline constexpr base::TimeDelta kSourceInstallTimeout = base::Hours(1);
inline constexpr base::TimeDelta kPackageInstallerTimeout = base::Minutes(10);
inline constexpr base::TimeDelta kSourceVerifyTimeout = base::Minutes(5);
inline constexpr base::TimeDelta kSourceHeartbeat = base::Seconds(15);

// install_package (native_runtime.rs:339-363). A checkout is built with its
// output appended to <data_root>/logs/source-install.log and `heartbeat`
// called while it builds; a package directory is verified and installed
// into `prefix` unless it is the prefix. Blocking.
base::expected<PackageManifest, std::string> InstallPackage(
    const PackageSource& source,
    const base::FilePath& data_root,
    const base::FilePath& prefix,
    base::FunctionRef<void(base::TimeDelta elapsed)> heartbeat);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_NATIVE_PACKAGE_H_
