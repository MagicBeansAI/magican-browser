// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/image_update.h"

#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/json/json_reader.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

base::Value Json(std::string_view json) {
  std::optional<base::Value> value =
      base::JSONReader::Read(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(value.has_value());
  return value ? std::move(*value) : base::Value();
}

void ExpectRef(std::string_view image,
               std::string_view registry,
               std::string_view repository,
               std::string_view reference) {
  const base::expected<OciImageRef, std::string> ref = ParseOciImageRef(image);
  ASSERT_TRUE(ref.has_value()) << image;
  EXPECT_EQ(ref->registry, registry) << image;
  EXPECT_EQ(ref->repository, repository) << image;
  EXPECT_EQ(ref->reference, reference) << image;
}

TEST(MagicanImageUpdate, CliArguments) {
  EXPECT_EQ(DockerImageDigestArgs("img:1"),
            (std::vector<std::string>{"image", "inspect", "--format",
                                      "{{index .RepoDigests 0}}", "img:1"}));
  EXPECT_EQ(DockerManifestInspectArgs("img:1"),
            (std::vector<std::string>{"manifest", "inspect", "img:1"}));
  EXPECT_EQ(AppleImageInspectArgs("img:1"),
            (std::vector<std::string>{"image", "inspect", "img:1"}));
}

// Tauri's parses_ghcr_image_reference_with_tag and
// parses_docker_hub_short_name_as_library_latest (apple.rs:913-939).
TEST(MagicanImageUpdate, ParsesImageReferencesAsTauri) {
  ExpectRef("ghcr.io/magicbeanbs100x/magician:latest", "ghcr.io",
            "magicbeanbs100x/magician", "latest");
  ExpectRef("alpine", "docker.io", "library/alpine", "latest");
  ExpectRef("  owner/app:2  ", "docker.io", "owner/app", "2");
  ExpectRef("localhost:5000/app", "localhost:5000", "app", "latest");
  ExpectRef("localhost/team/app:v1", "localhost", "team/app", "v1");
  ExpectRef("docker.io/nginx", "docker.io", "library/nginx", "latest");
  // A digest replaces any tag.
  ExpectRef("ghcr.io/o/app:1@sha256:abc", "ghcr.io", "o/app", "sha256:abc");
  EXPECT_FALSE(ParseOciImageRef("").has_value());
  EXPECT_FALSE(ParseOciImageRef("  ").has_value());
  const base::expected<OciImageRef, std::string> bare =
      ParseOciImageRef("ghcr.io");
  ASSERT_FALSE(bare.has_value());
  EXPECT_EQ(bare.error(), "image reference 'ghcr.io' has no repository");
}

TEST(MagicanImageUpdate, ManifestUrlIsHttpsWithDockerHubsHost) {
  EXPECT_EQ(RegistryManifestUrl({"ghcr.io", "o/app", "latest"}).spec(),
            "https://ghcr.io/v2/o/app/manifests/latest");
  EXPECT_EQ(RegistryManifestUrl({"docker.io", "library/alpine", "3"}).spec(),
            "https://registry-1.docker.io/v2/library/alpine/manifests/3");
  EXPECT_FALSE(RegistryManifestUrl({"bad host", "o/app", "latest"}).is_valid());
}

// Tauri's extracts_repo_digest_without_repository_prefix (apple.rs:941-952).
TEST(MagicanImageUpdate, ExtractsTheRepoDigestFirst) {
  EXPECT_EQ(ExtractDigest(Json(R"([{"repoDigests":
      ["ghcr.io/magicbeanbs100x/magician@sha256:abc123"]}])")),
            "sha256:abc123");
  EXPECT_EQ(ExtractDigest(Json(R"({"RepoDigests":["sha256:bare"]})")),
            "sha256:bare");
  // A repo digest anywhere beats a digest field.
  EXPECT_EQ(ExtractDigest(Json(R"({"a":{"digest":"sha256:field"},)"
                               R"("b":{"repoDigests":["r@sha256:repo"]}})")),
            "sha256:repo");
  // Then a sha256 digest field, then a sha256 id.
  EXPECT_EQ(
      ExtractDigest(Json(
          R"({"id":"sha256:id","x":{"digest":"md5:no","Digest":"sha256:d"}})")),
      "sha256:d");
  EXPECT_EQ(ExtractDigest(Json(R"([{"ID":"sha256:id"}])")), "sha256:id");
  EXPECT_EQ(ExtractDigest(Json(R"({"digest":"md5:no","id":"nope"})")),
            std::nullopt);
}

TEST(MagicanImageUpdate, LocalAndRemoteDigestsFromTheClis) {
  EXPECT_EQ(DockerLocalDigest("ghcr.io/o/app@sha256:1\n"),
            "ghcr.io/o/app@sha256:1");
  EXPECT_EQ(DockerLocalDigest(""), "");
  EXPECT_EQ(DockerManifestDigest(R"({"digest":"sha256:top"})"), "sha256:top");
  EXPECT_EQ(DockerManifestDigest(
                R"({"manifests":[{"digest":"sha256:first"},{"digest":"x"}]})"),
            "sha256:first");
  EXPECT_EQ(DockerManifestDigest(R"({"manifests":[]})"), std::nullopt);
  EXPECT_EQ(DockerManifestDigest("not json"), std::nullopt);
  EXPECT_EQ(AppleImageDigest(R"([{"index":{"digest":"sha256:a"}}])"),
            "sha256:a");
  EXPECT_EQ(AppleImageDigest("[]"), std::nullopt);
  EXPECT_EQ(AppleImageDigest("{"), std::nullopt);
}

// Tauri's parses_registry_bearer_challenge (apple.rs:974-984).
TEST(MagicanImageUpdate, ParsesTheBearerChallenge) {
  const std::optional<std::map<std::string, std::string>> params =
      ParseBearerChallenge(
          R"(Bearer realm="https://ghcr.io/token",service="ghcr.io",)"
          R"(scope="repository:owner/image:pull")");
  ASSERT_TRUE(params.has_value());
  EXPECT_EQ(params->at("realm"), "https://ghcr.io/token");
  EXPECT_EQ(params->at("service"), "ghcr.io");
  EXPECT_EQ(params->at("scope"), "repository:owner/image:pull");
  EXPECT_FALSE(ParseBearerChallenge(R"(Basic realm="x")").has_value());
  EXPECT_FALSE(ParseBearerChallenge("Bearer realm").has_value());
}

TEST(MagicanImageUpdate, TokenUrlNeedsAnHttpsRealm) {
  const OciImageRef ref{"docker.io", "library/alpine", "latest"};
  EXPECT_EQ(RegistryTokenUrl({{"realm", "https://auth.docker.io/token"},
                              {"service", "registry.docker.io"}},
                             ref)
                .spec(),
            "https://auth.docker.io/"
            "token?service=registry.docker.io&scope=repository%3Alibrary%"
            "2Falpine%3Apull");
  EXPECT_EQ(RegistryTokenUrl({{"realm", "https://ghcr.io/token"},
                              {"scope", "repository:o/app:pull"}},
                             ref)
                .spec(),
            "https://ghcr.io/token?scope=repository%3Ao%2Fapp%3Apull");
  EXPECT_FALSE(RegistryTokenUrl({{"realm", "http://auth.example/token"}}, ref)
                   .is_valid());
  EXPECT_FALSE(RegistryTokenUrl({{"service", "x"}}, ref).is_valid());
}

TEST(MagicanImageUpdate, TokenFromTheTokenResponse) {
  EXPECT_EQ(RegistryTokenFromBody(R"({"token":"t","access_token":"a"})"), "t");
  EXPECT_EQ(RegistryTokenFromBody(R"({"access_token":"a"})"), "a");
  // A present but non-string token does not fall back, as or_else does not.
  EXPECT_EQ(RegistryTokenFromBody(R"({"token":1,"access_token":"a"})"),
            std::nullopt);
  EXPECT_EQ(RegistryTokenFromBody("[]"), std::nullopt);
}

TEST(MagicanImageUpdate, UpdateStateAsTauriSerializesIt) {
  const base::Time now = base::Time::UnixEpoch() + base::Seconds(1700000000);
  EXPECT_EQ(LastCheckedText(now), "1700000000Z");
  EXPECT_EQ(LastCheckedText(base::Time::UnixEpoch() - base::Seconds(5)), "0Z");

  const base::DictValue update =
      UpdateStateValue("sha256:old", "sha256:new", "img", now);
  const base::DictValue* container = update.FindDict("container_update");
  ASSERT_TRUE(container);
  EXPECT_EQ(*container->FindString("current_digest"), "sha256:old");
  EXPECT_EQ(*container->FindString("remote_digest"), "sha256:new");
  EXPECT_EQ(*container->FindString("image"), "img");
  EXPECT_EQ(update.FindBool("has_app_update"), false);
  ASSERT_TRUE(update.Find("app_update_version"));
  EXPECT_TRUE(update.Find("app_update_version")->is_none());
  EXPECT_EQ(*update.FindString("last_checked"), "1700000000Z");

  for (const auto& [local, remote] :
       {std::pair{"sha256:same", "sha256:same"}, std::pair{"", "sha256:new"},
        std::pair{"sha256:old", ""}}) {
    const base::DictValue none = UpdateStateValue(local, remote, "img", now);
    ASSERT_TRUE(none.Find("container_update"));
    EXPECT_TRUE(none.Find("container_update")->is_none());
  }
}

}  // namespace
}  // namespace magican::runtime
