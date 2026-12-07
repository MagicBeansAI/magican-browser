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
#include "base/strings/strcat.h"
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

// A well-formed digest: "sha256:" and 64 copies of `hex`.
std::string Digest(char hex) {
  return base::StrCat({"sha256:", std::string(64, hex)});
}

// Whether UpdateStateValue reports no container update.
bool NoUpdate(std::string_view local, std::string_view remote) {
  const base::DictValue state =
      UpdateStateValue(local, remote, "img", base::Time::UnixEpoch());
  const base::Value* update = state.Find("container_update");
  return update && update->is_none();
}

TEST(MagicanImageUpdate, CliArguments) {
  EXPECT_EQ(DockerImageDigestArgs("img:1"),
            (std::vector<std::string>{"image", "inspect", "--format",
                                      "{{json .RepoDigests}}", "img:1"}));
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
      ParseOciImageRef("ghcr.io/");
  ASSERT_FALSE(bare.has_value());
  EXPECT_EQ(bare.error(), "image reference 'ghcr.io/' has no repository");
}

// X1 r2 I4: Docker's normalisation (distribution/reference normalize.go).
// A first component is a registry only when a '/' follows it, so a tagged
// Docker Hub short name is library/<name> with its tag.
TEST(MagicanImageUpdate, ParsesTaggedDockerHubShortNames) {
  ExpectRef("alpine:3", "docker.io", "library/alpine", "3");
  ExpectRef("redis:7.2.4", "docker.io", "library/redis", "7.2.4");
  ExpectRef("org/app:1.0", "docker.io", "org/app", "1.0");
  ExpectRef("alpine:3@sha256:abc", "docker.io", "library/alpine", "sha256:abc");
  ExpectRef("index.docker.io/alpine:3", "docker.io", "library/alpine", "3");
  ExpectRef("docker.io/org/app:2", "docker.io", "org/app", "2");
  // Registries: a dot, a port, localhost or an uppercase letter, then '/'.
  ExpectRef("registry.example.com:5000/team/app:v2",
            "registry.example.com:5000", "team/app", "v2");
  ExpectRef("myregistry:5000/app:3", "myregistry:5000", "app", "3");
  ExpectRef("localhost/app", "localhost", "app", "latest");
  ExpectRef("Registry/app:1", "Registry", "app", "1");
  // Without a '/', even a dotted name or a host and port is a Docker Hub
  // repository, as docker pull reads it.
  ExpectRef("ghcr.io", "docker.io", "library/ghcr.io", "latest");
  ExpectRef("localhost:5000", "docker.io", "library/localhost", "5000");
}

TEST(MagicanImageUpdate, ATaggedShortNameIsCheckedAtDockerHub) {
  const base::expected<OciImageRef, std::string> ref =
      ParseOciImageRef("alpine:3");
  ASSERT_TRUE(ref.has_value());
  EXPECT_EQ(RegistryManifestUrl(*ref).spec(),
            "https://registry-1.docker.io/v2/library/alpine/manifests/3");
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

using Digests = std::vector<std::string>;

// Self r1 I2: the configured repository's RepoDigests entries, without
// `repo@`, so they compare with the registry's digest.
TEST(MagicanImageUpdate, DockerLocalDigestsAreTheConfiguredRepositorys) {
  const std::string out =
      base::StrCat({R"(["other.io/x/y@)", Digest('2'), R"(","ghcr.io/o/app@)",
                    Digest('1'), "\"]\n"});
  EXPECT_EQ(DockerLocalDigests(out, "ghcr.io/o/app:latest"),
            Digests{Digest('1')});
  EXPECT_EQ(DockerLocalDigests(out, "ghcr.io/o/app"), Digests{Digest('1')});
  EXPECT_EQ(DockerLocalDigests(out, "other.io/x/y:2"), Digests{Digest('2')});
  // A pinned image matches its repository's entry.
  EXPECT_EQ(
      DockerLocalDigests(out, base::StrCat({"ghcr.io/o/app@", Digest('1')})),
      Digests{Digest('1')});
  // Docker records a Docker Hub image under its short name.
  const std::string hub = base::StrCat(
      {R"(["alpine@)", Digest('3'), R"(","me/app@)", Digest('4'), R"("])"});
  EXPECT_EQ(DockerLocalDigests(hub, "alpine:3"), Digests{Digest('3')});
  EXPECT_EQ(DockerLocalDigests(hub, "docker.io/library/alpine"),
            Digests{Digest('3')});
  EXPECT_EQ(DockerLocalDigests(hub, "docker.io/me/app:1"),
            Digests{Digest('4')});
  // X1 r2 I4: a tagged short name, and an organisation's, match too.
  EXPECT_EQ(DockerLocalDigests(hub, "me/app:2.1"), Digests{Digest('4')});
  EXPECT_EQ(DockerLocalDigests(hub, "index.docker.io/library/alpine:3"),
            Digests{Digest('3')});
  const std::string full =
      base::StrCat({R"(["docker.io/library/alpine@)", Digest('5'), R"("])"});
  EXPECT_EQ(DockerLocalDigests(full, "alpine:3"), Digests{Digest('5')});
  // No entry for the configured repository, or nothing to read.
  EXPECT_TRUE(DockerLocalDigests(out, "ghcr.io/o/other:latest").empty());
  EXPECT_TRUE(DockerLocalDigests(out, "o/app").empty());
  for (const std::string& none :
       {std::string("[]\n"), std::string("null\n"), std::string(""),
        std::string("not json"), base::StrCat({R"([")", Digest('1'), R"("])"}),
        base::StrCat({R"({"r":"ghcr.io/o/app@)", Digest('1'), R"("})"})}) {
    EXPECT_TRUE(DockerLocalDigests(none, "ghcr.io/o/app").empty()) << none;
  }
  EXPECT_TRUE(DockerLocalDigests(out, "").empty());
}

// Slice 4 self r2 m1: one image can carry several digests for the
// configured repository, in moby's sorted order rather than newest first.
// Every one is kept, and the image is current when the registry's digest
// is any of them.
TEST(MagicanImageUpdate, EveryRepoDigestOfTheRepositoryCounts) {
  const std::string image = "ghcr.io/o/app:latest";
  const std::string out =
      base::StrCat({R"(["ghcr.io/o/app@)", Digest('1'), R"(","other.io/x/y@)",
                    Digest('7'), R"(","ghcr.io/o/app@)", Digest('2'), R"("])"});
  const Digests local = DockerLocalDigests(out, image);
  EXPECT_EQ(local, (Digests{Digest('1'), Digest('2')}));
  // The registry's digest is the second entry, not the first: current.
  EXPECT_EQ(LocalDigestFor(local, Digest('2')), Digest('2'));
  EXPECT_TRUE(NoUpdate(LocalDigestFor(local, Digest('2')), Digest('2')));
  EXPECT_TRUE(NoUpdate(LocalDigestFor(local, Digest('1')), Digest('1')));
  // Another repository's digest never counts.
  EXPECT_FALSE(NoUpdate(LocalDigestFor(local, Digest('7')), Digest('7')));
  // None matches: an update, reported against the first entry.
  EXPECT_EQ(LocalDigestFor(local, Digest('3')), Digest('1'));
  EXPECT_FALSE(NoUpdate(LocalDigestFor(local, Digest('3')), Digest('3')));
  // An unknown remote, or no local digest, is never an update.
  EXPECT_EQ(LocalDigestFor(local, ""), Digest('1'));
  EXPECT_TRUE(NoUpdate(LocalDigestFor(local, ""), ""));
  EXPECT_EQ(LocalDigestFor({}, Digest('3')), "");
  EXPECT_TRUE(NoUpdate(LocalDigestFor({}, Digest('3')), Digest('3')));
}

// Self r2 n7: with no match, the fallback is the first well-formed digest,
// so a malformed first entry cannot turn an update into "unknown".
TEST(MagicanImageUpdate, TheFallbackLocalDigestIsWellFormed) {
  const Digests local = {"sha256:short", Digest('1')};
  EXPECT_EQ(LocalDigestFor(local, Digest('3')), Digest('1'));
  EXPECT_FALSE(NoUpdate(LocalDigestFor(local, Digest('3')), Digest('3')));
  EXPECT_EQ(LocalDigestFor(local, Digest('1')), Digest('1'));
  EXPECT_EQ(LocalDigestFor({"sha256:short", "md5:abc"}, Digest('3')), "");
  EXPECT_TRUE(
      NoUpdate(LocalDigestFor({"sha256:short"}, Digest('3')), Digest('3')));
}

// Self r1 I2: Docker compares the RepoDigests entry with the registry's
// digest for the tag, which RegistryDigestFetch asks for with the
// manifest-list Accept list, so both sides are the same kind of digest.
TEST(MagicanImageUpdate, DockerUpdateComparesLikeDigests) {
  const std::string image = "ghcr.io/o/app:latest";
  // Multi-arch: RepoDigests records the index digest, which the registry
  // answers for the tag. Tauri's other side was manifests[0]'s platform
  // digest, so it always reported an update.
  const Digests multi_arch = DockerLocalDigests(
      base::StrCat({R"(["ghcr.io/o/app@)", Digest('1'), R"("])"}), image);
  EXPECT_EQ(multi_arch, Digests{Digest('1')});
  EXPECT_TRUE(NoUpdate(LocalDigestFor(multi_arch, Digest('1')), Digest('1')));
  // A newer index on the registry is an update, reported without `repo@`.
  EXPECT_FALSE(NoUpdate(LocalDigestFor(multi_arch, Digest('2')), Digest('2')));
  const base::DictValue state =
      UpdateStateValue(LocalDigestFor(multi_arch, Digest('2')), Digest('2'),
                       image, base::Time::UnixEpoch());
  const base::DictValue* update = state.FindDict("container_update");
  ASSERT_TRUE(update);
  EXPECT_EQ(*update->FindString("current_digest"), Digest('1'));
  EXPECT_EQ(*update->FindString("remote_digest"), Digest('2'));
  // Single-arch: both sides are the one manifest's digest.
  const Digests single_arch = DockerLocalDigests(
      base::StrCat({R"(["ghcr.io/o/app@)", Digest('5'), R"("])"}), image);
  EXPECT_TRUE(NoUpdate(LocalDigestFor(single_arch, Digest('5')), Digest('5')));
  EXPECT_FALSE(NoUpdate(LocalDigestFor(single_arch, Digest('6')), Digest('6')));
  // No local digest (never pulled, or built locally): unknown.
  const Digests missing = DockerLocalDigests("[]\n", image);
  EXPECT_TRUE(missing.empty());
  EXPECT_TRUE(NoUpdate(LocalDigestFor(missing, Digest('2')), Digest('2')));
}

// Slice 4 self r2 m2: without Docker-Content-Digest, the digest is the
// SHA-256 of the body's exact bytes (vectors from `shasum -a 256`), never a
// digest found inside it, and unknown for a body that is not a v2 manifest.
TEST(MagicanImageUpdate, ManifestBodyDigestHashesTheExactBytes) {
  const std::string index =
      R"({"schemaVersion":2,)"
      R"("mediaType":"application/vnd.oci.image.index.v1+json",)"
      R"("manifests":[{"digest":"sha256:)" +
      std::string(64, '1') + R"("}]})";
  EXPECT_EQ(ManifestBodyDigest(index),
            "sha256:"
            "6fde819fc3d587e93e019c64854a60be4e7c1fe62f675911e6c7528011a0ffd6");
  EXPECT_NE(ManifestBodyDigest(index), Digest('1'));
  // One more byte is another manifest.
  EXPECT_EQ(ManifestBodyDigest(index + "\n"),
            "sha256:"
            "997c6005d92099f22dadeeab00f9239a2860bf2067ffc82184f074360e31a289");
  const std::string manifest =
      R"({"schemaVersion": 2, "config": {"digest": "sha256:)" +
      std::string(64, '2') + R"("}})";
  EXPECT_EQ(ManifestBodyDigest(manifest),
            "sha256:"
            "e8074286c31e718301012bac08e90af1f90dcc7e7fded0eaeb425763c77bcb5f");
  EXPECT_TRUE(IsSha256Digest(ManifestBodyDigest(manifest)));
  for (const std::string& unknown :
       {std::string(""), std::string("not json"), std::string("[]"),
        std::string(R"({"schemaVersion":1})"),
        std::string(R"({"schemaVersion":"2"})"),
        std::string(R"({"manifests":[]})"),
        std::string("<html>rate limited</html>")}) {
    EXPECT_EQ(ManifestBodyDigest(unknown), "") << unknown;
  }
}

// Self r1 m5: anything but sha256 and 64 lowercase hex digits is unknown,
// never an update.
TEST(MagicanImageUpdate, MalformedDigestsAreUnknown) {
  EXPECT_TRUE(IsSha256Digest(Digest('0')));
  EXPECT_TRUE(IsSha256Digest(Digest('f')));
  const std::string valid = Digest('1');
  for (const std::string& bad :
       {std::string(""), std::string("sha256:1"), Digest('A'), Digest('g'),
        base::StrCat({"sha256:", std::string(63, '1')}),
        base::StrCat({"sha256:", std::string(65, '1')}),
        base::StrCat({"sha512:", std::string(64, '1')}),
        base::StrCat({"ghcr.io/o/app@", Digest('2')}),
        base::StrCat({Digest('2'), "\n"}), base::StrCat({" ", Digest('2')})}) {
    EXPECT_FALSE(IsSha256Digest(bad)) << bad;
    EXPECT_TRUE(NoUpdate(valid, bad)) << bad;
    EXPECT_TRUE(NoUpdate(bad, valid)) << bad;
  }
  EXPECT_TRUE(NoUpdate("sha256:old", "sha256:new"));
}

TEST(MagicanImageUpdate, AppleLocalDigestFromTheCli) {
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
  // Self r1 I1: anything not a b64token is refused, never put in a header.
  EXPECT_EQ(RegistryTokenFromBody(R"({"token":"eyJ.a-b_c~d+e/f=="})"),
            "eyJ.a-b_c~d+e/f==");
  for (const char* body :
       {R"({"token":"a\nb"})", R"({"token":"a\u0000b"})", R"({"token":"a\r"})",
        R"({"token":"a b"})", R"({"token":""})", R"({"token":"=abc"})",
        R"({"token":"ab=c"})"}) {
    EXPECT_EQ(RegistryTokenFromBody(body), std::nullopt) << body;
  }
  // At most 8 KiB.
  const std::string longest(8192, 'a');
  EXPECT_EQ(
      RegistryTokenFromBody(base::StrCat({R"({"token":")", longest, R"("})"})),
      longest);
  EXPECT_EQ(
      RegistryTokenFromBody(base::StrCat({R"({"token":")", longest, R"(a"})"})),
      std::nullopt);
}

TEST(MagicanImageUpdate, UpdateStateAsTauriSerializesIt) {
  const base::Time now = base::Time::UnixEpoch() + base::Seconds(1700000000);
  EXPECT_EQ(LastCheckedText(now), "1700000000Z");
  EXPECT_EQ(LastCheckedText(base::Time::UnixEpoch() - base::Seconds(5)), "0Z");

  const base::DictValue update =
      UpdateStateValue(Digest('a'), Digest('b'), "img", now);
  const base::DictValue* container = update.FindDict("container_update");
  ASSERT_TRUE(container);
  EXPECT_EQ(*container->FindString("current_digest"), Digest('a'));
  EXPECT_EQ(*container->FindString("remote_digest"), Digest('b'));
  EXPECT_EQ(*container->FindString("image"), "img");
  EXPECT_EQ(update.FindBool("has_app_update"), false);
  ASSERT_TRUE(update.Find("app_update_version"));
  EXPECT_TRUE(update.Find("app_update_version")->is_none());
  EXPECT_EQ(*update.FindString("last_checked"), "1700000000Z");

  EXPECT_TRUE(NoUpdate(Digest('a'), Digest('a')));
  EXPECT_TRUE(NoUpdate("", Digest('b')));
  EXPECT_TRUE(NoUpdate(Digest('a'), ""));
}

// The image update's one rule (R1 design, section 4), in the order Tauri's
// apply asks it (updater.rs:129-143): a missing container answers before a
// digest pin, and a pin before another image.
TEST(MagicanImageUpdate, TheRuleRefusesInTaurisOrder) {
  ImageUpdateSubject subject;
  EXPECT_EQ(ImageUpdateRefusalFor(subject), ImageUpdateRefusal::kNoRuntime);
  EXPECT_EQ(ImageUpdateFactsRefusal(false, true),
            ImageUpdateRefusal::kNoRuntime);
  EXPECT_EQ(ImageUpdateFactsRefusal(false, false),
            ImageUpdateRefusal::kNoRuntime);
  subject.has_runtime = true;
  EXPECT_EQ(ImageUpdateRefusalFor(subject),
            ImageUpdateRefusal::kConfigUnreadable);
  EXPECT_EQ(ImageUpdateFactsRefusal(true, false),
            ImageUpdateRefusal::kConfigUnreadable);
  subject.config_loads = true;
  EXPECT_EQ(ImageUpdateFactsRefusal(true, true), ImageUpdateRefusal::kNone);
  // The record is read only once the two facts pass, and there is as yet no
  // container.
  EXPECT_EQ(ImageUpdateRefusalFor(subject),
            ImageUpdateRefusal::kNoContainer);
  // A pinned image with no container is the missing container, as Tauri's.
  subject.configured_image = "ghcr.io/x/magician@sha256:abc";
  EXPECT_EQ(ImageUpdateRefusalFor(subject),
            ImageUpdateRefusal::kNoContainer);
  subject.has_container = true;
  subject.recorded_image = "ghcr.io/x/magician@sha256:abc";
  EXPECT_EQ(ImageUpdateRefusalFor(subject),
            ImageUpdateRefusal::kPinnedByDigest);
  // A pin answers before another image does.
  subject.recorded_image = "other:1";
  EXPECT_EQ(ImageUpdateRefusalFor(subject),
            ImageUpdateRefusal::kPinnedByDigest);
  subject.configured_image = "ghcr.io/x/magician:latest";
  EXPECT_EQ(ImageUpdateRefusalFor(subject), ImageUpdateRefusal::kOtherImage);
  subject.recorded_image = subject.configured_image;
  EXPECT_EQ(ImageUpdateRefusalFor(subject), ImageUpdateRefusal::kNone);
  // The legacy tag matches (setup.rs:321-330).
  subject.recorded_image = "magician:previous";
  EXPECT_EQ(ImageUpdateRefusalFor(subject), ImageUpdateRefusal::kNone);
}

TEST(MagicanImageUpdate, TheRecordedImageMatchesAsTauris) {
  constexpr std::string_view kConfigured = "ghcr.io/x/magician:latest";
  // No image in the record, the configured reference, or the tag an older
  // Desktop updater started a recovered backend under.
  EXPECT_TRUE(ManagedContainerImageMatches("", kConfigured));
  EXPECT_TRUE(ManagedContainerImageMatches(kConfigured, kConfigured));
  EXPECT_TRUE(ManagedContainerImageMatches("magician:previous", kConfigured));
  EXPECT_TRUE(ManagedContainerImageMatches(
      "docker.io/library/magician:previous", kConfigured));
  EXPECT_FALSE(ManagedContainerImageMatches(
      "ghcr.io/x/magician:previous", kConfigured));
  EXPECT_FALSE(
      ManagedContainerImageMatches("ghcr.io/x/magician:v1", kConfigured));
  EXPECT_FALSE(
      ManagedContainerImageMatches("other/magician:latest", kConfigured));
  EXPECT_FALSE(ManagedContainerImageMatches(kConfigured, ""));
}

TEST(MagicanImageUpdate, EachRefusalHasItsText) {
  EXPECT_TRUE(ImageUpdateRefusalText(ImageUpdateRefusal::kNone).empty());
  EXPECT_EQ(ImageUpdateRefusalText(ImageUpdateRefusal::kNoRuntime),
            "No runtime available");
  // Tauri's four (updater.rs:130-142).
  EXPECT_EQ(ImageUpdateRefusalText(ImageUpdateRefusal::kNoContainer),
            "Install the managed backend before updating it");
  EXPECT_EQ(
      ImageUpdateRefusalText(ImageUpdateRefusal::kPinnedByDigest),
      "This container image is pinned by digest. Change the configured image "
      "to update it.");
  EXPECT_EQ(ImageUpdateRefusalText(ImageUpdateRefusal::kOtherImage),
            "The current backend uses a different image. Run setup to change "
            "the image.");
  // Worded as recreate_loopback's refusal of the same file
  // (container_runtime.h).
  EXPECT_EQ(ImageUpdateRefusalText(ImageUpdateRefusal::kConfigUnreadable),
            "Nothing was updated: magician.toml could not be read. Fix it, "
            "then try again.");
  // Every refusal but kNone has one.
  for (ImageUpdateRefusal refusal :
       {ImageUpdateRefusal::kNoRuntime, ImageUpdateRefusal::kConfigUnreadable,
        ImageUpdateRefusal::kNoContainer,
        ImageUpdateRefusal::kPinnedByDigest,
        ImageUpdateRefusal::kOtherImage}) {
    SCOPED_TRACE(static_cast<int>(refusal));
    EXPECT_FALSE(ImageUpdateRefusalText(refusal).empty());
  }
}

// A refusal is the check's "no container_update" (updater.rs:87-92): no
// digest is known, so nothing is offered.
TEST(MagicanImageUpdate, ARefusedCheckOffersNothing) {
  const base::Time now = base::Time::UnixEpoch() + base::Seconds(1700000000);
  const base::DictValue refused =
      UpdateStateValue("", "", "img", now);
  ASSERT_TRUE(refused.Find("container_update"));
  EXPECT_TRUE(refused.Find("container_update")->is_none());
  EXPECT_EQ(refused.FindBool("has_app_update"), false);
}

}  // namespace
}  // namespace magican::runtime
