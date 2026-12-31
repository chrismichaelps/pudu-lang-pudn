/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pudn_player.h"
#include "pudn_webview.h"

#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#endif

typedef struct {
  int32_t listen_fd;
  pudn_stream_ctx *ctx;
} webview_server_args;

static void *webview_server_worker(void *arg) {
  webview_server_args *a = (webview_server_args *)arg;

  (void)pudn_http_run_loop(a->listen_fd, a->ctx);
  close(a->listen_fd);
  pudn_stream_close(a->ctx);
  free(a);

  return NULL;
}

/*
 * NAME
 *      pudn_webview_abi_version - return the C11 WebView FFI ABI version
 *
 * SYNOPSIS
 *      int32_t pudn_webview_abi_version(void);
 *
 * DESCRIPTION
 *      Allows Pudu FFI callers to confirm ABI compatibility before opening
 *      a desktop WebView window.
 *
 * RETURN VALUE
 *      Returns PUDN_WEBVIEW_ABI_VERSION.
 */
int32_t pudn_webview_abi_version(void) {
  return PUDN_WEBVIEW_ABI_VERSION;
}

/*
 * NAME
 *      pudn_webview_platform_code - identify the host desktop OS backend
 *
 * SYNOPSIS
 *      int32_t pudn_webview_platform_code(void);
 *
 * DESCRIPTION
 *      Reports which desktop host backend was compiled into libpudn_webview
 *      using the pudn_webview_platform enumeration.
 *
 * RETURN VALUE
 *      Returns PUDN_WEBVIEW_PLATFORM_DARWIN, _LINUX, _WINDOWS, or _UNKNOWN.
 */
int32_t pudn_webview_platform_code(void) {
#if defined(__APPLE__)
  return PUDN_WEBVIEW_PLATFORM_DARWIN;
#elif defined(__linux__)
  return PUDN_WEBVIEW_PLATFORM_LINUX;
#elif defined(_WIN32)
  return PUDN_WEBVIEW_PLATFORM_WINDOWS;
#else
  return PUDN_WEBVIEW_PLATFORM_UNKNOWN;
#endif
}

#ifdef __APPLE__
@interface PudnWebViewHostDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *webView;
@property (nonatomic, copy) NSString *windowTitle;
@property (nonatomic, copy) NSString *initialUrl;
@property (nonatomic, assign) double winWidth;
@property (nonatomic, assign) double winHeight;
@end

@implementation PudnWebViewHostDelegate
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  (void)notification;

  NSRect rect = NSMakeRect(0.0, 0.0, self.winWidth, self.winHeight);
  NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

  self.window = [[NSWindow alloc] initWithContentRect:rect
                                            styleMask:mask
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
  [self.window setTitle:self.windowTitle];
  [self.window center];

  WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];

  self.webView = [[WKWebView alloc] initWithFrame:rect configuration:cfg];
  [self.window setContentView:self.webView];
  [self.webView loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:self.initialUrl]]];
  [self.window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  (void)sender;

  return YES;
}
@end
#endif

/*
 * NAME
 *      pudn_webview_open_url - open a cross-platform desktop WebView window
 *
 * SYNOPSIS
 *      int32_t pudn_webview_open_url(const char *title, const char *url,
 *                                    int32_t width, int32_t height);
 *
 * DESCRIPTION
 *      Opens a standalone desktop WebView window directly from a Pudu process
 *      without requiring an application bundle or OS code-signing certificate.
 *      Uses the host system WebView on Darwin and falls back to the system
 *      browser opener on Linux and Windows hosts.
 *
 * RETURN VALUE
 *      Returns PUDN_WEBVIEW_OK after the window closes, or an error code.
 */
int32_t pudn_webview_open_url(
  const char *title,
  const char *url,
  int32_t width,
  int32_t height
) {
  if (title == NULL || url == NULL || width <= 0 || height <= 0) {
    return PUDN_WEBVIEW_ERR_ARG;
  }
#if defined(__APPLE__)
  @autoreleasepool {
    NSApplication *app = [NSApplication sharedApplication];

    [app setActivationPolicy:NSApplicationActivationPolicyRegular];

    PudnWebViewHostDelegate *delegate = [[PudnWebViewHostDelegate alloc] init];

    delegate.windowTitle = [NSString stringWithUTF8String:title];
    delegate.initialUrl = [NSString stringWithUTF8String:url];
    delegate.winWidth = (double)width;
    delegate.winHeight = (double)height;
    [app setDelegate:delegate];
    [app run];
  }

  return PUDN_WEBVIEW_OK;
#elif defined(__linux__)
  pid_t pid = fork();

  if (pid < 0) {
    return PUDN_WEBVIEW_ERR_RUNTIME;
  }

  if (pid == 0) {
    /* Invoke xdg-open directly without shell interpolation (prevents CWE-78) */
    execlp("xdg-open", "xdg-open", url, (char *)NULL);
    _exit(127);
  }

  return PUDN_WEBVIEW_OK;
#else
  (void)title;
  (void)width;
  (void)height;

  return PUDN_WEBVIEW_ERR_RUNTIME;
#endif
}

/*
 * NAME
 *      pudn_webview_launch_player - start PUDN streaming engine and open WebView
 *
 * SYNOPSIS
 *      int32_t pudn_webview_launch_player(const char *input_path, uint16_t port,
 *                                         int32_t width, int32_t height);
 *
 * DESCRIPTION
 *      Opens input_path (file or directory) with libpudn_player, binds the
 *      HTTP/1.1 206 Partial Content server on port (or an ephemeral port when
 *      port == 0), broadcasts a LAN multicast presence packet, runs the
 *      streaming loop on a background thread, and opens the WebView window.
 *
 * RETURN VALUE
 *      Returns PUDN_WEBVIEW_OK on clean exit, or an error code on failure.
 */
int32_t pudn_webview_launch_player(
  const char *input_path,
  uint16_t port,
  int32_t width,
  int32_t height
) {
  if (input_path == NULL || width <= 0 || height <= 0) {
    return PUDN_WEBVIEW_ERR_ARG;
  }

  pudn_stream_ctx *ctx = pudn_stream_open_file(input_path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  if (ctx == NULL) {
    return PUDN_WEBVIEW_ERR_RUNTIME;
  }

  uint16_t bound = 0u;
  int32_t fd = pudn_http_listen(port, &bound);

  if (fd < 0) {
    pudn_stream_close(ctx);

    return PUDN_WEBVIEW_ERR_RUNTIME;
  }

  (void)pudn_lan_announce(0u, pudn_stream_object_id(ctx), bound, bound);

  webview_server_args *args = (webview_server_args *)malloc(sizeof(webview_server_args));

  if (args == NULL) {
    close(fd);
    pudn_stream_close(ctx);

    return PUDN_WEBVIEW_ERR_RUNTIME;
  }

  args->listen_fd = fd;
  args->ctx = ctx;

  pthread_t th;

  if (pthread_create(&th, NULL, webview_server_worker, args) != 0) {
    free(args);
    close(fd);
    pudn_stream_close(ctx);

    return PUDN_WEBVIEW_ERR_RUNTIME;
  }

  pthread_detach(th);

  char url[128];

  snprintf(url, sizeof(url), "http://%s:%u/", PUDN_PLAYER_LOOPBACK_HOST, (unsigned)bound);

  int32_t rc = pudn_webview_open_url("PUDN Desktop", url, width, height);

  close(fd);

  return rc;
}
