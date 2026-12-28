/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Lightweight native macOS Cocoa + WKWebView desktop application embedding
 * libpudn_player in-process with native drag-and-drop, Cmd+O file/folder
 * opening, LAN multicast announcement, and pudn:// URL scheme handling.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include <pthread.h>
#include <unistd.h>
#include "pudn_player.h"

#define DESKTOP_WINDOW_WIDTH 980.0
#define DESKTOP_WINDOW_HEIGHT 720.0

typedef struct {
  int32_t listen_fd;
  pudn_stream_ctx *ctx;
} server_thread_args;

static void *player_server_thread(void *arg) {
  server_thread_args *a = (server_thread_args *)arg;
  (void)pudn_http_run_loop(a->listen_fd, a->ctx);
  close(a->listen_fd);
  pudn_stream_close(a->ctx);
  free(a);
  return NULL;
}

@interface PudnDropWebView : WKWebView
@property (nonatomic, copy) void (^onFileDropped)(NSString *path);
@end

@implementation PudnDropWebView
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
  (void)sender;
  return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
  NSPasteboard *pb = [sender draggingPasteboard];
  NSArray<NSURL *> *urls = [pb readObjectsForClasses:@[[NSURL class]] options:nil];
  if (urls.count > 0 && urls[0].isFileURL && self.onFileDropped != nil) {
    self.onFileDropped(urls[0].path);
    return YES;
  }
  return NO;
}
@end

@interface PudnDesktopDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) PudnDropWebView *webView;
@property (nonatomic, copy) NSString *initialPath;
@property (nonatomic, assign) int32_t activeListenFd;
@end

@implementation PudnDesktopDelegate

- (void)openStreamForPath:(NSString *)path {
  if (path == nil || path.length == 0) {
    return;
  }
  if (self.activeListenFd >= 0) {
    close(self.activeListenFd);
    self.activeListenFd = -1;
  }

  pudn_stream_ctx *ctx = pudn_stream_open_file(path.UTF8String, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);
  if (ctx == NULL) {
    return;
  }
  uint16_t bound_port = 0u;
  int32_t fd = pudn_http_listen(0u, &bound_port);
  if (fd < 0) {
    pudn_stream_close(ctx);
    return;
  }

  self.activeListenFd = fd;
  (void)pudn_lan_announce(0u, pudn_stream_object_id(ctx), bound_port, bound_port);

  server_thread_args *args = (server_thread_args *)malloc(sizeof(server_thread_args));
  args->listen_fd = fd;
  args->ctx = ctx;
  pthread_t th;
  if (pthread_create(&th, NULL, player_server_thread, args) == 0) {
    pthread_detach(th);
  }

  NSString *urlStr = [NSString stringWithFormat:@"http://%s:%u/", PUDN_PLAYER_LOOPBACK_HOST, (unsigned)bound_port];
  [self.webView loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:urlStr]]];
  [self.window setTitle:[NSString stringWithFormat:@"PUDN Desktop — %@", path.lastPathComponent]];
}

- (void)openFileDialog:(id)sender {
  (void)sender;
  NSOpenPanel *panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = YES;
  panel.canChooseDirectories = YES;
  panel.allowsMultipleSelection = NO;
  if ([panel runModal] == NSModalResponseOK && panel.URL != nil) {
    [self openStreamForPath:panel.URL.path];
  }
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  (void)notification;
  self.activeListenFd = -1;

  NSRect frame = NSMakeRect(0.0, 0.0, DESKTOP_WINDOW_WIDTH, DESKTOP_WINDOW_HEIGHT);
  NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
  self.window = [[NSWindow alloc] initWithContentRect:frame
                                            styleMask:style
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
  [self.window setTitle:@"PUDN Desktop"];
  [self.window center];

  WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
  self.webView = [[PudnDropWebView alloc] initWithFrame:frame configuration:cfg];
  [self.webView registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
  __weak typeof(self) weakSelf = self;
  self.webView.onFileDropped = ^(NSString *path) {
    [weakSelf openStreamForPath:path];
  };
  [self.window setContentView:self.webView];

  NSMenu *menubar = [[NSMenu alloc] init];
  NSMenuItem *appMenuItem = [[NSMenuItem alloc] init];
  [menubar addItem:appMenuItem];
  [NSApp setMainMenu:menubar];

  NSMenu *appMenu = [[NSMenu alloc] init];
  [appMenu addItemWithTitle:@"Open File or Folder..."
                     action:@selector(openFileDialog:)
              keyEquivalent:@"o"];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"Quit PUDN Desktop"
                     action:@selector(terminate:)
              keyEquivalent:@"q"];
  [appMenuItem setSubmenu:appMenu];

  if (self.initialPath != nil && self.initialPath.length > 0) {
    [self openStreamForPath:self.initialPath];
  } else {
    NSString *welcome =
      @"<!doctype html><html><body style='margin:0;background:#0e1116;color:#e6edf3;"
      @"font-family:system-ui,sans-serif;display:flex;align-items:center;justify-content:center;"
      @"height:100vh;text-align:center'><div><h1>PUDN Desktop</h1>"
      @"<p style='color:#8b949e'>Drop any file or folder onto this window, or press Cmd+O to stream.</p>"
      @"</div></body></html>";
    [self.webView loadHTMLString:welcome baseURL:nil];
  }

  [self.window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)application:(NSApplication *)sender openFile:(NSString *)filename {
  (void)sender;
  [self openStreamForPath:filename];
  return YES;
}

- (void)application:(NSApplication *)application openURLs:(NSArray<NSURL *> *)urls {
  (void)application;
  if (urls.count > 0 && urls[0].isFileURL) {
    [self openStreamForPath:urls[0].path];
  }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  (void)sender;
  return YES;
}
@end

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    NSApplication *app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    PudnDesktopDelegate *delegate = [[PudnDesktopDelegate alloc] init];
    if (argc >= 2) {
      delegate.initialPath = [NSString stringWithUTF8String:argv[1]];
    }
    [app setDelegate:delegate];
    [app run];
  }
  return 0;
}
