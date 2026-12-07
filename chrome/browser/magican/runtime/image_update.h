// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_IMAGE_UPDATE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_IMAGE_UPDATE_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "url/gurl.h"

// The update check compares local and remote container digests and projects
// the independent signed app feed result.
namespace magican::runtime {

struct AppUpdateCheckState;

enum class ContainerUpdateSource { kManual, kScheduled };

struct ContainerUpdateOffer {
  std::string image;
  std::string current_digest;
  std::string remote_digest;
};

// argv after the CLI.
// Docker image_digest (container/docker.rs:368-379), but every RepoDigests
// entry as JSON, not only the first, so the configured repository's entry
// can be picked (self r1 I2).
std::vector<std::string> DockerImageDigestArgs(std::string_view image);
// Apple Container image_digest (container/apple.rs:391-396).
std::vector<std::string> AppleImageInspectArgs(std::string_view image);

// Docker's local digests from the `{{json .RepoDigests}}` output: the digest
// after the `@` of every `repo@sha256:...` entry whose registry and
// repository are `image`'s, as ParseOciImageRef reads both, in output
// order. Each is a digest the registry recorded for a pull: for a
// multi-arch image, the index digest. Empty when there is none or the
// output does not parse.
//
// One image can carry several for one repository: the same image re-pushed
// under a new index digest (buildx provenance changes it on every build),
// or two tags with different indexes. moby lists them sorted, not newest
// first, so every one is kept and LocalDigestFor picks (slice 4 self r2
// m1).
//
// A deliberate fix of Tauri (self r1 I2; impl-C2-p2-02-s4.md deviation 12):
// Tauri compared the whole `repo@sha256:...` text with a platform digest
// from `docker manifest inspect`, which never matched for a multi-arch
// image and was empty for a single-arch one. The remote side is now
// RegistryDigestFetch's index digest, as for Apple Container.
std::vector<std::string> DockerLocalDigests(std::string_view out,
                                            std::string_view image);

// The local digest to compare with `remote_digest`: `remote_digest` itself
// when any of `local_digests` is it, so the image is current when the
// registry's digest is any one it was pulled under; else the first of
// `local_digests` that IsSha256Digest accepts (self r2 n7); else "". An
// update is reported only when none matches (slice 4 self r2 m1).
std::string LocalDigestFor(const std::vector<std::string>& local_digests,
                           std::string_view remote_digest);

// extract_digest (apple.rs:554-609): a RepoDigests entry's digest, else a
// sha256 "digest" field anywhere, else a sha256 "id" field anywhere.
// Objects are searched in key order, as serde_json's map is sorted.
std::optional<std::string> ExtractDigest(const base::Value& value);

// Apple Container's local digest from `container image inspect` JSON.
std::optional<std::string> AppleImageDigest(std::string_view json);

// A manifest's own digest from its body, for a GET answer without
// Docker-Content-Digest: "sha256:" and the lowercase hex SHA-256 of exactly
// these bytes, which is how a registry names a manifest and what Docker
// records in RepoDigests. Only for a JSON object with "schemaVersion": 2,
// as every OCI index and manifest and Docker v2 manifest and list is;
// anything else is "" (unknown), so an error page never reads as an
// update. Tauri's extract_digest took manifests[0].digest or
// config.digest, which name other objects (slice 4 self r2 m2).
std::string ManifestBodyDigest(std::string_view body);

// OciImageRef (apple.rs:611-616).
struct OciImageRef {
  std::string registry;
  std::string repository;
  std::string reference;
};

// parse_oci_image_ref (apple.rs:618-667) with Docker's registry rule
// (distribution/reference normalize.go, X1 r2 I4): the first component is
// the registry only when a '/' follows it and it holds '.' or ':', is
// "localhost", or has an uppercase letter; index.docker.io is docker.io.
// Otherwise the registry is docker.io and a one-component repository gets
// "library/". The tag is after the last ':' past the last '/' ("latest"
// without one), and a digest after '@' replaces it. So "alpine:3" is
// docker.io, library/alpine, 3, and "org/x:1" is docker.io, org/x, 1. Both
// DockerLocalDigests and the registry fetch read references through this.
base::expected<OciImageRef, std::string> ParseOciImageRef(
    std::string_view image);

// remote_oci_digest's manifest URL (apple.rs:674-684), with Docker Hub's
// registry host. Invalid when the URL does not parse as https.
GURL RegistryManifestUrl(const OciImageRef& ref);

// send_manifest_request's Accept header (apple.rs:792-801).
inline constexpr char kManifestAccept[] =
    "application/vnd.oci.image.index.v1+json, "
    "application/vnd.oci.image.manifest.v1+json, "
    "application/vnd.docker.distribution.manifest.list.v2+json, "
    "application/vnd.docker.distribution.manifest.v2+json";

// parse_bearer_challenge (apple.rs:868-877): `Bearer k="v",k=v`, or
// nullopt.
std::optional<std::map<std::string, std::string>> ParseBearerChallenge(
    std::string_view challenge);

// bearer_token_for_challenge's token URL (apple.rs:820-847): the realm with
// `service` and `scope` (default repository:<repo>:pull) added. Invalid
// unless the realm is an https URL; Tauri also follows an http realm.
GURL RegistryTokenUrl(const std::map<std::string, std::string>& challenge,
                      const OciImageRef& ref);

// The token response's "token", else its "access_token" (apple.rs:861-865).
std::optional<std::string> RegistryTokenFromBody(std::string_view body);

// chrono_now_iso (updater.rs:332-337): whole seconds since the epoch, then
// "Z".
std::string LastCheckedText(base::Time now);

// Whether `digest` is `sha256:` and 64 lowercase hex digits (self r1 m5).
bool IsSha256Digest(std::string_view digest);

// The image update's refusals, as one rule for the check and the apply (R1
// design, section 4). Tauri decided them twice, in check_container_update
// and in perform_container_update (updater.rs:87-92, 118-143); here both
// read this. The check turns any refusal into no container_update and keeps
// its own error for the first; the apply answers the text.
enum class ImageUpdateRefusal {
  // Nothing refuses the update.
  kNone,
  // Tauri would hold no container runtime: no magician.toml, a stack it
  // does not manage, or a remote engine (activation_restart.h).
  kNoRuntime,
  // magician.toml does not load, so the container's name and image are not
  // the file's.
  kConfigUnreadable,
  // The managed container does not exist.
  kNoContainer,
  // The configured image is pinned by a digest, so no pull changes it.
  kPinnedByDigest,
  // The container was created from another image than the configured one.
  kOtherImage,
};

// What the rule reads: whether Tauri would hold a container runtime
// (HasContainerRuntime), whether magician.toml loaded (RuntimeFacts), and
// the managed container's record of itself (ContainerRecord), if it has one.
struct ImageUpdateSubject {
  bool has_runtime = false;
  bool config_loads = false;
  bool has_container = false;
  std::string_view recorded_image;
  std::string_view configured_image;
};

// The rule's first two answers, which need no CLI: who reads the record
// asks them before any inspect runs.
ImageUpdateRefusal ImageUpdateFactsRefusal(bool has_runtime,
                                           bool config_loads);

// The whole rule, in the order Tauri's apply asks it (updater.rs:129-143):
// the runtime and the file, then the container, the digest pin and the
// image its record names.
ImageUpdateRefusal ImageUpdateRefusalFor(const ImageUpdateSubject& subject);

// managed_container_image_matches (setup.rs:321-330): the record names no
// image, the configured reference, or the legacy tag an older Desktop
// updater started a recovered backend under.
bool ManagedContainerImageMatches(std::string_view current,
                                  std::string_view configured);

// "No runtime available": Tauri's answer to a runtime command when it holds
// no container runtime (commands.rs:1847 for start_container, :1886 for
// stop_container). The design gives the check's error and the apply's the
// same text (R1 design, section 4); Tauri's apply said "This Desktop does
// not manage the selected backend container" (updater.rs:118-120).
inline constexpr char kImageUpdateNoRuntimeError[] = "No runtime available";
// Worded as RecreateLoopbackRefusal's (container_runtime.h): a file that
// does not load would update a container the defaults name.
inline constexpr char kImageUpdateConfigError[] =
    "Nothing was updated: magician.toml could not be read. Fix it, then try "
    "again.";
inline constexpr char kImageUpdateNoContainerError[] =
    "Install the managed backend before updating it";
inline constexpr char kImageUpdatePinnedError[] =
    "This container image is pinned by digest. Change the configured image "
    "to update it.";
inline constexpr char kImageUpdateOtherImageError[] =
    "The current backend uses a different image. Run setup to change the "
    "image.";

// The apply's text for a refusal; empty for kNone.
std::string_view ImageUpdateRefusalText(ImageUpdateRefusal refusal);

// UpdateState (updater.rs:15-29): container_update when both digests are
// known and differ; empty means unknown, as Tauri's unwrap_or_default. A
// digest that is not IsSha256Digest is unknown too, so registry or CLI
// text never reads as an update (self r1 m5).
base::DictValue UpdateStateValue(std::string_view local_digest,
                                 std::string_view remote_digest,
                                 std::string_view image,
                                 base::Time now);
base::DictValue UpdateStateValue(std::string_view local_digest,
                                 std::string_view remote_digest,
                                 std::string_view image,
                                 base::Time now,
                                 const AppUpdateCheckState& app);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_IMAGE_UPDATE_H_
