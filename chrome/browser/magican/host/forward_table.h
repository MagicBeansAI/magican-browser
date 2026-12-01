// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_FORWARD_TABLE_H_
#define CHROME_BROWSER_MAGICAN_HOST_FORWARD_TABLE_H_

#include <string_view>

namespace magican::host {

bool IsCheckedHostRoute(std::string_view method, std::string_view path);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_FORWARD_TABLE_H_
