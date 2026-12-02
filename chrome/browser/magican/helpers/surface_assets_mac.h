// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_ASSETS_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_ASSETS_MAC_H_

#import <WebKit/WebKit.h>

namespace magican::helpers {

inline NSString* const kSurfaceScheme = @"magican";
inline NSString* const kSurfaceHost = @"desktop-helpers";

bool IsSurfaceDocument(NSURL* url, NSURL* expected);
bool HasSurfaceAssets(bool orb);

}  // namespace magican::helpers

@interface MagicanSurfaceAssets : NSObject <WKURLSchemeHandler>
- (instancetype)initWithDocument:(NSURL*)document orb:(BOOL)orb;
@end

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SURFACE_ASSETS_MAC_H_
