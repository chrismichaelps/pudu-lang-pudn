/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Files the system asks the app to open, on macOS. Their paths are left in the
 * folder the app already collects from, one file for each path.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_folder[PATH_MAX];

static int is_descriptor(const char *path) {
  const char *dot = strrchr(path, '.');
  struct stat st;

  return dot != NULL && strcasecmp(dot, ".pudn") == 0 && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* Written under a hidden name first, because the folder may be read at any moment */
static void leave(const char *path) {
  char hidden[PATH_MAX], ready[PATH_MAX];
  uuid_t id;
  uuid_string_t name;

  uuid_generate(id);
  uuid_unparse_lower(id, name);

  int a = snprintf(hidden, sizeof(hidden), "%s.%s", g_folder, name);
  int b = snprintf(ready, sizeof(ready), "%s/open-%s", g_folder, name);

  if (a < 0 || b < 0 || (size_t)a >= sizeof(hidden) || (size_t)b >= sizeof(ready)) {
    return;
  }

  (void)mkdir(g_folder, 0700);

  int fd = open(hidden, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

  if (fd < 0) {
    return;
  }

  size_t len = strlen(path);
  int written = write(fd, path, len) == (ssize_t)len;

  if (close(fd) != 0 || !written || rename(hidden, ready) != 0) {
    (void)unlink(hidden);
  }
}

static OSErr open_documents(const AppleEvent *event, AppleEvent *reply, SRefCon unused) {
  (void)reply;
  (void)unused;

  AEDescList files = { typeNull, NULL };
  long count = 0;
  OSErr rc = AEGetParamDesc(event, keyDirectObject, typeAEList, &files);

  if (rc != noErr || AECountItems(&files, &count) != noErr) {
    count = 0;
  }

  for (long i = 1; i <= count; ++i) {
    char text[PATH_MAX * 3], path[PATH_MAX];
    AEKeyword key;
    DescType type;
    Size size = 0;

    if (AEGetNthPtr(&files, i, typeFileURL, &key, &type, text, sizeof(text), &size) != noErr || size <= 0 || (size_t)size > sizeof(text)) {
      continue;
    }

    CFURLRef url = CFURLCreateWithBytes(NULL, (const UInt8 *)text, size, kCFStringEncodingUTF8, NULL);

    if (url != NULL && CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof(path)) && is_descriptor(path)) {
      leave(path);
    }

    if (url != NULL) {
      CFRelease(url);
    }
  }

  (void)AEDisposeDesc(&files);

  return rc;
}

static void take_over(CFNotificationCenterRef center, void *observer, CFNotificationName name, const void *object, CFDictionaryRef info) {
  (void)center;
  (void)observer;
  (void)name;
  (void)object;
  (void)info;
  (void)AEInstallEventHandler(kCoreEventClass, kAEOpenDocuments, NewAEEventHandlerUPP(open_documents), NULL, false);
}

/*
 * NAME
 *      pudn_open_into - collect the files the system asks the app to open
 *
 * DESCRIPTION
 *      Call it before the app starts. The system's own handler is set while the
 *      app launches, and the file a launch is for arrives right after, so ours
 *      takes its place on the notice between the two.
 */
int32_t pudn_open_into(const char *folder) {
  if (folder == NULL || folder[0] != '/' || strlen(folder) >= sizeof(g_folder)) {
    return 0;
  }

  memcpy(g_folder, folder, strlen(folder) + 1u);
  CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), g_folder, take_over,
                                  CFSTR("NSApplicationWillFinishLaunchingNotification"), NULL,
                                  CFNotificationSuspensionBehaviorDeliverImmediately);

  return 1;
}
