// Copyright 2010 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "net/http/http_request_info.h"

#include <utility>

#include "base/functional/bind.h"
#include "net/base/network_anonymization_key.h"
#include "net/base/network_isolation_key.h"
#include "net/dns/public/secure_dns_policy.h"

namespace net {

ExactNavigationDispatchPermit::ExactNavigationDispatchPermit(
    GURL url,
    base::OnceCallback<void(bool)> settlement)
    : url_(std::move(url)), settlement_(std::move(settlement)) {}

ExactNavigationDispatchPermit::~ExactNavigationDispatchPermit() {
  Retire();
}

bool ExactNavigationDispatchPermit::Arm(const IPEndPoint& destination,
                                        base::Time deadline) {
  const auto sampled_ticks = base::TimeTicks::Now();
  const auto duration = deadline - base::Time::Now();
  base::AutoLock lock(lock_);
  // The first native transport supports direct public IPv4 only. An address
  // rewritten by tunnelling, NAT64 or a proxy cannot share this permit.
  if (!settlement_ || destination_ || duration <= base::TimeDelta() ||
      duration > base::Milliseconds(750) || !url_.SchemeIs("https") ||
      url_.has_ref() || url_.has_username() || url_.has_password() ||
      destination.port() != url_.EffectiveIntPort() ||
      !destination.address().IsIPv4() ||
      !destination.address().IsPubliclyRoutable()) {
    return false;
  }
  destination_ = destination;
  deadline_ = deadline;
  monotonic_deadline_ = sampled_ticks + duration;
  return true;
}

base::OnceClosure ExactNavigationDispatchPermit::Claim(const GURL& url,
                                                       const IPEndPoint& peer) {
  base::OnceCallback<void(bool)> settlement;
  {
    base::AutoLock lock(lock_);
    if (!settlement_) {
      return {};
    }
    settlement = std::move(settlement_);
    if (url == url_ && destination_ && peer == *destination_ &&
        base::Time::Now() < deadline_ &&
        base::TimeTicks::Now() < monotonic_deadline_) {
      return base::BindOnce(std::move(settlement), true);
    }
  }
  std::move(settlement).Run(false);
  return {};
}

void ExactNavigationDispatchPermit::Retire() {
  base::OnceCallback<void(bool)> settlement;
  {
    base::AutoLock lock(lock_);
    settlement = std::move(settlement_);
  }
  if (settlement) {
    std::move(settlement).Run(false);
  }
}

HttpRequestInfo::HttpRequestInfo() = default;

HttpRequestInfo::HttpRequestInfo(const HttpRequestInfo& other) = default;
HttpRequestInfo& HttpRequestInfo::operator=(const HttpRequestInfo& other) =
    default;
HttpRequestInfo::HttpRequestInfo(HttpRequestInfo&& other) = default;
HttpRequestInfo& HttpRequestInfo::operator=(HttpRequestInfo&& other) = default;

HttpRequestInfo::~HttpRequestInfo() = default;

bool HttpRequestInfo::IsConsistent() const {
  return network_anonymization_key ==
         NetworkAnonymizationKey::CreateFromNetworkIsolationKey(
             network_isolation_key);
}

}  // namespace net
