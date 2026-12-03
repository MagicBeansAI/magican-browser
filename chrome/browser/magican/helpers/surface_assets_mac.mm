// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#import "chrome/browser/magican/helpers/surface_assets_mac.h"

#include <CommonCrypto/CommonDigest.h>

namespace {

NSURL* AssetRoot(bool orb) {
  NSURL* root = [NSBundle.mainBundle.resourceURL.URLByResolvingSymlinksInPath
      URLByAppendingPathComponent:@"desktop-helpers"
                      isDirectory:YES];
  return [root URLByAppendingPathComponent:orb ? @"orb" : @"ui"
                               isDirectory:YES];
}

NSURLComponents* LocalURL(NSURL* url) {
  if (!url) {
    return nil;
  }
  NSURLComponents* parts = [NSURLComponents componentsWithURL:url
                                      resolvingAgainstBaseURL:NO];
  if (![parts.scheme isEqualToString:magican::helpers::kSurfaceScheme] ||
      ![parts.host isEqualToString:magican::helpers::kSurfaceHost] ||
      parts.port || parts.user || parts.password || parts.fragment) {
    return nil;
  }
  return parts;
}

NSString* AssetType(NSString* path, bool orb) {
  // The SvelteKit application and the helper-orb Vite build have distinct
  // roots. Only scripts emitted by the matching build may execute.
  NSDictionary<NSString*, NSString*>* types = @{
    @"js" : @"text/javascript",
    @"css" : @"text/css",
    @"png" : @"image/png",
    @"jpg" : @"image/jpeg",
    @"jpeg" : @"image/jpeg",
    @"webp" : @"image/webp",
    @"avif" : @"image/avif",
    @"gif" : @"image/gif",
    @"svg" : @"image/svg+xml",
    @"ico" : @"image/x-icon",
    @"woff" : @"font/woff",
    @"woff2" : @"font/woff2",
    @"ttf" : @"font/ttf",
  };
  NSString* extension = path.pathExtension;
  bool bundled = [path hasPrefix:orb ? @"/assets/" : @"/_app/immutable/"];
  if (!bundled && ([extension isEqualToString:@"js"] ||
                   [extension isEqualToString:@"css"])) {
    return nil;
  }
  return types[extension];
}

NSData* ReadAsset(NSURL* root, NSString* path) {
  NSURL* file = [root URLByAppendingPathComponent:path];
  NSURL* resolved = file.URLByResolvingSymlinksInPath;
  if (!resolved.path || ![resolved.path isEqualToString:file.path] ||
      ![resolved.path hasPrefix:[root.path stringByAppendingString:@"/"]]) {
    return nil;
  }
  NSNumber* regular = nil;
  NSNumber* size = nil;
  constexpr unsigned long long kMaxAssetSize = 16 * 1024 * 1024;
  if (![resolved getResourceValue:&regular
                           forKey:NSURLIsRegularFileKey
                            error:nil] ||
      !regular.boolValue ||
      ![resolved getResourceValue:&size forKey:NSURLFileSizeKey error:nil] ||
      size.unsignedLongLongValue > kMaxAssetSize) {
    return nil;
  }
  return [NSData dataWithContentsOfURL:resolved
                               options:NSDataReadingMappedIfSafe
                                 error:nil];
}

NSString* ContentPolicy(NSData* document) {
  // Pin the inline bootstrap scripts in the signed HTML. Runtime content
  // cannot add another script, navigate a frame or request network access.
  NSString* html = [[NSString alloc] initWithData:document
                                         encoding:NSUTF8StringEncoding];
  if (!html) {
    return nil;
  }
  NSMutableString* policy = [NSMutableString
      stringWithString:
          @"default-src 'none'; base-uri 'none'; form-action 'none'; "
          @"frame-ancestors 'none'; img-src magican://desktop-helpers data:; "
          @"font-src magican://desktop-helpers; "
          @"style-src magican://desktop-helpers 'unsafe-inline'; "
          @"script-src magican://desktop-helpers"];
  NSRegularExpression* scripts = [NSRegularExpression
      regularExpressionWithPattern:@"<script\\b[^>]*>(.*?)</script\\s*>"
                           options:NSRegularExpressionDotMatchesLineSeparators |
                                   NSRegularExpressionCaseInsensitive
                             error:nil];
  for (NSTextCheckingResult* match in
       [scripts matchesInString:html
                        options:0
                          range:NSMakeRange(0, html.length)]) {
    NSString* source = [html substringWithRange:[match rangeAtIndex:1]];
    // HTML input preprocessing normalizes carriage returns before CSP hashes.
    source = [[source stringByReplacingOccurrencesOfString:@"\r\n"
                                                withString:@"\n"]
        stringByReplacingOccurrencesOfString:@"\r"
                                  withString:@"\n"];
    NSData* bytes = [source dataUsingEncoding:NSUTF8StringEncoding];
    if (bytes.length) {
      unsigned char hash[CC_SHA256_DIGEST_LENGTH];
      CC_SHA256(bytes.bytes, static_cast<CC_LONG>(bytes.length), hash);
      NSData* digest = [NSData dataWithBytes:hash length:sizeof(hash)];
      [policy appendFormat:@" 'sha256-%@'",
                           [digest base64EncodedStringWithOptions:0]];
    }
  }
  return policy;
}

}  // namespace

namespace magican::helpers {

bool IsSurfaceDocument(NSURL* url, NSURL* expected) {
  NSURLComponents* parts = LocalURL(url);
  if (!parts) {
    return false;
  }
  NSURLComponents* route = LocalURL(expected);
  if (![parts.percentEncodedPath isEqualToString:route.percentEncodedPath]) {
    return false;
  }
  if ([parts.percentEncodedPath isEqualToString:@"/hud"]) {
    return !parts.query ||
           [parts.percentEncodedQuery isEqualToString:@"mode=window"];
  }
  return (!parts.query && !route.query) ||
         [parts.percentEncodedQuery isEqualToString:route.percentEncodedQuery];
}

bool HasSurfaceAssets(bool orb) {
  return ReadAsset(AssetRoot(orb), @"index.html") != nil;
}

}  // namespace magican::helpers

@implementation MagicanSurfaceAssets {
  NSURL* _document;
  NSURL* _root;
  BOOL _orb;
}

- (instancetype)initWithDocument:(NSURL*)document orb:(BOOL)orb {
  if ((self = [super init])) {
    _document = document;
    _root = AssetRoot(orb);
    _orb = orb;
  }
  return self;
}

- (void)webView:(WKWebView*)webView
    startURLSchemeTask:(id<WKURLSchemeTask>)task {
  NSURLRequest* request = task.request;
  NSURLComponents* url = LocalURL(request.URL);
  bool document = magican::helpers::IsSurfaceDocument(request.URL, _document);
  NSString* path = url.percentEncodedPath;
  NSString* destination = [request valueForHTTPHeaderField:@"Sec-Fetch-Dest"];
  NSString* mime = nil;
  NSData* body = nil;
  if ([request.HTTPMethod isEqualToString:@"GET"] && url && path.length > 1) {
    if (document &&
        (!destination || [destination isEqualToString:@"document"])) {
      mime = @"text/html; charset=utf-8";
      body = ReadAsset(_root, @"index.html");
    } else if (!url.query &&
               [path rangeOfCharacterFromSet:
                         [[NSCharacterSet characterSetWithCharactersInString:
                                              @"abcdefghijklmnopqrstuvwxyzABCDE"
                                              @"FGHIJKLMNOPQRSTUVWXYZ"
                                              @"0123456789-._/"] invertedSet]]
                       .location == NSNotFound &&
               ![path containsString:@"//"] &&
               ![path.pathComponents containsObject:@"."] &&
               ![path.pathComponents containsObject:@".."]) {
      mime = AssetType(path, _orb);
      if (mime) {
        body = ReadAsset(_root, [path substringFromIndex:1]);
      }
    }
  }
  if (!body || !mime) {
    [task
        didFailWithError:[NSError errorWithDomain:NSURLErrorDomain
                                             code:NSURLErrorResourceUnavailable
                                         userInfo:nil]];
    return;
  }

  NSMutableDictionary* headers = [@{
    @"Content-Type" : mime,
    @"X-Content-Type-Options" : @"nosniff",
    @"Cache-Control" : @"no-store"
  } mutableCopy];
  if (document) {
    NSString* policy = ContentPolicy(body);
    if (!policy) {
      [task
          didFailWithError:[NSError
                               errorWithDomain:NSURLErrorDomain
                                          code:NSURLErrorCannotDecodeContentData
                                      userInfo:nil]];
      return;
    }
    headers[@"Content-Security-Policy"] = policy;
  }
  [task didReceiveResponse:[[NSHTTPURLResponse alloc] initWithURL:request.URL
                                                       statusCode:200
                                                      HTTPVersion:@"HTTP/1.1"
                                                     headerFields:headers]];
  [task didReceiveData:body];
  [task didFinish];
}

- (void)webView:(WKWebView*)webView
    stopURLSchemeTask:(id<WKURLSchemeTask>)task {
  // Each task is served synchronously on WebKit's delegate sequence.
}

@end
