/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Cross-platform C11 WebView FFI ABI for Pudu-native desktop execution
 * without platform app-store bundles or code-signing wrappers.
 */
#ifndef PUDN_WEBVIEW_H
#define PUDN_WEBVIEW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_WEBVIEW_ABI_VERSION 1
#define PUDN_WEBVIEW_OK 0
#define PUDN_WEBVIEW_ERR_ARG (-1)
#define PUDN_WEBVIEW_ERR_RUNTIME (-2)

typedef enum {
  PUDN_WEBVIEW_PLATFORM_UNKNOWN = 0,
  PUDN_WEBVIEW_PLATFORM_DARWIN = 1,
  PUDN_WEBVIEW_PLATFORM_LINUX = 2,
  PUDN_WEBVIEW_PLATFORM_WINDOWS = 3
} pudn_webview_platform;

int32_t pudn_webview_abi_version(void);
int32_t pudn_webview_platform_code(void);
int32_t pudn_webview_open_url(
  const char *title,
  const char *url,
  int32_t width,
  int32_t height
);
int32_t pudn_webview_launch_player(
  const char *input_path,
  uint16_t port,
  int32_t width,
  int32_t height
);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_WEBVIEW_H */
