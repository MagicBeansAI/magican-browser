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

// The pure half of Tauri's check_for_updates (commands.rs:1502,1930-1942,
// updater.rs:32-77), P2-02 slice 4: the local against the remote image
// digest. The browser has no app update of its own (has_app_update is
// always false, as updater.rs:69 answers with no updater configured).
namespace magican::runtime {

// argv after the CLI.
// Docker image_digest (container/docker.rs:368-379).
std::vector<std::string> DockerImageDigestArgs(std::string_view image);
// Docker remote_image_digest (docker.rs:387-423), which asks the registry
// itself.
std::vector<std::string> DockerManifestInspectArgs(std::string_view image);
// Apple Container image_digest (container/apple.rs:391-396).
std::vector<std::string> AppleImageInspectArgs(std::string_view image);

// Docker's local digest: the trimmed `{{index .RepoDigests 0}}` output.
// Empty output gives "", as Tauri's Ok("") does.
std::string DockerLocalDigest(std::string_view out);

// Docker's remote digest from `docker manifest inspect` JSON: the top-level
// "digest", else the first entry of "manifests" (docker.rs:404-420).
std::optional<std::string> DockerManifestDigest(std::string_view json);

// extract_digest (apple.rs:554-609): a RepoDigests entry's digest, else a
// sha256 "digest" field anywhere, else a sha256 "id" field anywhere.
// Objects are searched in key order, as serde_json's map is sorted.
std::optional<std::string> ExtractDigest(const base::Value& value);

// Apple Container's local digest from `container image inspect` JSON.
std::optional<std::string> AppleImageDigest(std::string_view json);

// OciImageRef (apple.rs:611-616).
struct OciImageRef {
  std::string registry;
  std::string repository;
  std::string reference;
};

// parse_oci_image_ref (apple.rs:618-667).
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

// UpdateState (updater.rs:15-29): container_update when both digests are
// known and differ; empty means unknown, as Tauri's unwrap_or_default.
base::DictValue UpdateStateValue(std::string_view local_digest,
                                 std::string_view remote_digest,
                                 std::string_view image,
                                 base::Time now);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_IMAGE_UPDATE_H_
