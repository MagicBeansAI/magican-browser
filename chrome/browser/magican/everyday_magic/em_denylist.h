// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DENYLIST_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DENYLIST_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "url/gurl.h"

class GURL;

namespace magican::em {

// Browser-owned sensitive-origin denylist. The seed lives in
// em_denylist.cc (webmail and messaging, banking, health, identity and
// login, password vaults, payment, private workspaces). It changes only
// by a reviewed edit of that list.
//
// User exclusions are the profile list pref
// `magican.everyday_magic.denied_hosts`. Admin exclusions are
// `magican.everyday_magic.denied_hosts_admin` (a managed pref). Each entry
// is a host or a host suffix. Matching is on a domain boundary after the
// host is lower-cased and a trailing dot is removed: `chase.com` matches
// `www.chase.com` and does not match `notchase.com`. An entry that
// contains a scheme, a slash, a space or a port is ignored.
//
// Checked before a detector is installed and again before a moment is sent.
enum class CorrespondenceKind { kMail, kChat };

class Denylist {
 public:
  Denylist(std::vector<std::string> user, std::vector<std::string> admin);
  Denylist(const Denylist&);
  Denylist& operator=(const Denylist&) = default;
  ~Denylist();

  bool Matches(const GURL& url) const;
  // A separate selection-only classification. User and admin bans still win.
  std::optional<CorrespondenceKind> CorrespondenceFor(const GURL& url) const;

 private:
  std::vector<std::string> extra_;
};

// Drops entries that are not a bare host suffix.
std::vector<std::string> NormalizeExtraHosts(const std::vector<std::string>& raw);

bool HostMatchesSuffix(std::string_view host, std::string_view suffix);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_DENYLIST_H_
