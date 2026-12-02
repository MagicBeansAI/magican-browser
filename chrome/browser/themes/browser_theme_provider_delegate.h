// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_THEMES_BROWSER_THEME_PROVIDER_DELEGATE_H_
#define CHROME_BROWSER_THEMES_BROWSER_THEME_PROVIDER_DELEGATE_H_

class CustomThemeSupplier;

// Provides Browser-specific theme information.
class BrowserThemeProviderDelegate {
 public:
  virtual ~BrowserThemeProviderDelegate() = default;
  virtual CustomThemeSupplier* GetThemeSupplier() const = 0;
  // Image, tint, and display lookups. The browser frame uses this so a baked
  // palette can hide an installed image theme without swapping it out.
  virtual CustomThemeSupplier* GetPaintThemeSupplier() const {
    return GetThemeSupplier();
  }
  virtual bool ShouldUseCustomFrame() const = 0;
};

#endif  // CHROME_BROWSER_THEMES_BROWSER_THEME_PROVIDER_DELEGATE_H_
