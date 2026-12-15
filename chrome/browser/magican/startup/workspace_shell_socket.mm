// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_shell_socket.h"

#import <CFNetwork/CFNetwork.h>
#import <Foundation/Foundation.h>

#include <memory>
#include <utility>

#include "base/functional/callback.h"
#include "base/strings/strcat.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "url/gurl.h"

@interface MagicanWorkspaceSocketDelegate : NSObject <NSURLSessionTaskDelegate>
@end

@implementation MagicanWorkspaceSocketDelegate
- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completion {
  completion(nil);
  [task cancel];
}
@end

namespace magican::startup {
namespace {

constexpr size_t kMaxFrameBytes = 8 * 1024;

}  // namespace

class WorkspaceShellSocket::Connection {
 public:
  Connection(NSURLSession* session, NSURLSessionWebSocketTask* socket)
      : session(session), socket(socket) {}

  ~Connection() { [session invalidateAndCancel]; }

  NSURLSession* __strong const session;
  NSURLSessionWebSocketTask* __strong const socket;
};

std::unique_ptr<WorkspaceShellSocket> WorkspaceShellSocket::Open(
    const GURL& engine,
    std::string_view bearer,
    std::string_view cursor) {
  // Accept only a literal loopback. The stream never sends its credential
  // through DNS, a proxy, or an HTTP redirect.
  if (!engine.SchemeIsHTTPOrHTTPS() ||
      (engine.host() != "127.0.0.1" && engine.host() != "[::1]") ||
      engine.has_username() || engine.has_password() || bearer.empty()) {
    return nullptr;
  }
  GURL::Replacements scheme;
  scheme.SetSchemeStr(engine.SchemeIs("https") ? "wss" : "ws");
  const GURL target = engine
                          .Resolve(base::StrCat({
                              "/api/magician/v2/workspace-window/shell-socket",
                              cursor.empty() ? "" : "?cursor=",
                              cursor,
                          }))
                          .ReplaceComponents(scheme);
  NSURL* url = [NSURL URLWithString:base::SysUTF8ToNSString(target.spec())];
  if (!target.is_valid() || !url) {
    return nullptr;
  }
  NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
  [request setValue:base::SysUTF8ToNSString(base::StrCat({"Bearer ", bearer}))
      forHTTPHeaderField:@"Authorization"];

  NSURLSessionConfiguration* config =
      [NSURLSessionConfiguration ephemeralSessionConfiguration];
  config.HTTPShouldSetCookies = NO;
  config.HTTPCookieStorage = nil;
  config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
  config.URLCredentialStorage = nil;
  config.URLCache = nil;
  config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
  config.timeoutIntervalForRequest = 8;
  config.timeoutIntervalForResource = 120;
  config.connectionProxyDictionary = @{
    (__bridge NSString*)kCFNetworkProxiesHTTPEnable : @NO,
    (__bridge NSString*)kCFNetworkProxiesHTTPSEnable : @NO,
    (__bridge NSString*)kCFNetworkProxiesSOCKSEnable : @NO,
    (__bridge NSString*)kCFNetworkProxiesProxyAutoConfigEnable : @NO,
    (__bridge NSString*)kCFNetworkProxiesProxyAutoDiscoveryEnable : @NO,
  };
  NSURLSession* session = [NSURLSession
      sessionWithConfiguration:config
                      delegate:[[MagicanWorkspaceSocketDelegate alloc] init]
                 delegateQueue:nil];
  NSURLSessionWebSocketTask* task = [session webSocketTaskWithRequest:request];
  if (!task) {
    [session invalidateAndCancel];
    return nullptr;
  }
  task.maximumMessageSize = kMaxFrameBytes;
  [task resume];
  return std::unique_ptr<WorkspaceShellSocket>(
      new WorkspaceShellSocket(std::make_unique<Connection>(session, task)));
}

WorkspaceShellSocket::WorkspaceShellSocket(
    std::unique_ptr<Connection> connection)
    : connection_(std::move(connection)) {}

WorkspaceShellSocket::~WorkspaceShellSocket() = default;

void WorkspaceShellSocket::Read(std::string acknowledgement, ReadReply reply) {
  auto done = std::make_shared<ReadReply>(
      base::BindPostTaskToCurrentDefault(std::move(reply)));
  __weak NSURLSessionWebSocketTask* weak_task = connection_->socket;
  void (^receive)(void) = ^{
    NSURLSessionWebSocketTask* task = weak_task;
    if (!task) {
      std::move(*done).Run(std::nullopt);
      return;
    }
    [task receiveMessageWithCompletionHandler:^(
              NSURLSessionWebSocketMessage* message, NSError* error) {
      if (error || !message ||
          message.type != NSURLSessionWebSocketMessageTypeString ||
          [message.string lengthOfBytesUsingEncoding:NSUTF8StringEncoding] >
              kMaxFrameBytes) {
        std::move(*done).Run(std::nullopt);
        return;
      }
      std::move(*done).Run(base::SysNSStringToUTF8(message.string));
    }];
  };
  if (acknowledgement.empty()) {
    receive();
    return;
  }
  auto* message = [[NSURLSessionWebSocketMessage alloc]
      initWithString:base::SysUTF8ToNSString(acknowledgement)];
  [connection_->socket sendMessage:message
                 completionHandler:^(NSError* error) {
                   if (error) {
                     std::move(*done).Run(std::nullopt);
                     return;
                   }
                   receive();
                 }];
}

}  // namespace magican::startup
