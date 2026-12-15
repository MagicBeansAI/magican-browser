// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_denylist.h"

#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_util.h"

namespace magican::em {
namespace {

// Seed. Update path: edit this list in review. Do not fetch it.
// Hosts only, already lower-case, no leading dot. Matching is by domain
// boundary (see HostMatchesSuffix).
constexpr std::string_view kSeed[] = {
    // Webmail and messaging.
    "mail.google.com",
    "gmail.com",
    "inbox.google.com",
    "outlook.live.com",
    "outlook.office.com",
    "outlook.office365.com",
    "mail.yahoo.com",
    "proton.me",
    "protonmail.com",
    "mail.proton.me",
    "fastmail.com",
    "mail.zoho.com",
    "icloud.com",
    "web.whatsapp.com",
    "whatsapp.com",
    "messages.google.com",
    "slack.com",
    "discord.com",
    "web.telegram.org",
    "telegram.org",
    "messenger.com",
    "signal.org",
    "app.element.io",
    "teams.microsoft.com",
    "teams.live.com",
    // Banking and payment.
    "chase.com",
    "wellsfargo.com",
    "bankofamerica.com",
    "citibank.com",
    "citi.com",
    "capitalone.com",
    "americanexpress.com",
    "amex.com",
    "paypal.com",
    "venmo.com",
    "cash.app",
    "schwab.com",
    "fidelity.com",
    "vanguard.com",
    "hsbc.com",
    "barclays.co.uk",
    "lloydsbank.com",
    "revolut.com",
    "wise.com",
    "stripe.com",
    "square.com",
    "squareup.com",
    "pay.google.com",
    "payments.google.com",
    // Health.
    "mychart.com",
    "healthcare.gov",
    "followmyhealth.com",
    "healow.com",
    "kp.org",
    "myhealth.va.gov",
    // Identity and login.
    "accounts.google.com",
    "login.microsoftonline.com",
    "login.live.com",
    "login.yahoo.com",
    "appleid.apple.com",
    "auth0.com",
    "okta.com",
    "onelogin.com",
    "duosecurity.com",
    // Password vaults.
    "1password.com",
    "1password.ca",
    "bitwarden.com",
    "lastpass.com",
    "dashlane.com",
    "keepersecurity.com",
    // Private workspaces.
    "drive.google.com",
    "docs.google.com",
    "notion.so",
    "notion.site",
    "dropbox.com",
    "box.com",
    "atlassian.net",
    "sharepoint.com",
    "onedrive.live.com",
};

bool PlausibleSuffix(std::string_view host) {
  if (host.empty() || host.size() > 253 || host.front() == '.' ||
      host.back() == '.') {
    return false;
  }
  bool dot = false;
  for (const char c : host) {
    if (c == '.') {
      dot = true;
      continue;
    }
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '-' || c == '_';
    if (!ok) {
      return false;
    }
  }
  return dot;
}

std::string BareHost(std::string_view host) {
  std::string lower = base::ToLowerASCII(host);
  if (lower.ends_with('.')) {
    lower.pop_back();
  }
  return lower;
}

}  // namespace

bool HostMatchesSuffix(std::string_view host, std::string_view suffix) {
  if (suffix.empty() || host.empty()) {
    return false;
  }
  if (host == suffix) {
    return true;
  }
  return host.size() > suffix.size() &&
         host.substr(host.size() - suffix.size()) == suffix &&
         host[host.size() - suffix.size() - 1] == '.';
}

std::vector<std::string> NormalizeExtraHosts(const std::vector<std::string>& raw) {
  std::vector<std::string> out;
  out.reserve(raw.size());
  for (const std::string& entry : raw) {
    const std::string host = BareHost(entry);
    if (!PlausibleSuffix(host)) {
      continue;
    }
    out.push_back(host);
  }
  return out;
}

Denylist::Denylist(const Denylist&) = default;

Denylist::~Denylist() = default;

Denylist::Denylist(std::vector<std::string> user, std::vector<std::string> admin) {
  extra_ = NormalizeExtraHosts(user);
  const std::vector<std::string> managed = NormalizeExtraHosts(admin);
  extra_.insert(extra_.end(), managed.begin(), managed.end());
}

bool Denylist::Matches(const GURL& url) const {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) {
    return false;
  }
  const std::string host = BareHost(url.host());
  for (const std::string_view suffix : kSeed) {
    if (HostMatchesSuffix(host, suffix)) {
      return true;
    }
  }
  for (const std::string& suffix : extra_) {
    if (HostMatchesSuffix(host, suffix)) {
      return true;
    }
  }
  return false;
}

std::optional<CorrespondenceKind> Denylist::CorrespondenceFor(
    const GURL& url) const {
  if (!url.is_valid() || !url.SchemeIs("https") ||
      url.EffectiveIntPort() != 443 || url.has_username() ||
      url.has_password()) {
    return std::nullopt;
  }
  for (const auto& suffix : extra_) {
    if (HostMatchesSuffix(url.host(), suffix)) {
      return std::nullopt;
    }
  }
  // Only the reviewed document origins are peers of this private path.
  if (url.host() == "mail.google.com") {
    return CorrespondenceKind::kMail;
  }
  if (url.host() == "web.whatsapp.com") {
    return CorrespondenceKind::kChat;
  }
  return std::nullopt;
}

}  // namespace magican::em
