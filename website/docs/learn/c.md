---
title: "C library"
description: "Build libpudn_sdk, link a C program against it, and call the flat session functions declared in pudn_sdk.h, with a complete share example."
level: "intermediate"
---

# C library

The `libpudn_sdk` library is the native engine that both the Pudu package and the `pudn` command use. Its public interface is declared in [`pudn_sdk.h`](https://github.com/chrismichaelps/pudu-lang-pudn/blob/dev/packages/sdk/native/pudn_sdk/include/pudn_sdk.h), which declares ABI version 3. The flat call `pudn_session_add_source` adds a web address to an object. A program that calls the library through that header can use the same sessions, objects, and links as the other two front ends.

The library is installed with the build script when a prefix is given. Installation places the library in a `lib` folder, the header in an `include` folder, and the command in a `bin` folder under the prefix. The program must be linked with `-lm -pthread`, and it finds the library at run time through the system loader. On macOS the installed name is `@rpath/libpudn_sdk.dylib`, so a compiled program also needs an rpath to the library folder, which the `-Wl,-rpath` option supplies. On Linux the loader path is set with `LD_LIBRARY_PATH`, or the library is installed to a folder that the loader already searches.

```bash
PREFIX=<folder> bash packages/sdk/native/pudn_sdk/build.sh
```

The header contains two sets of calls. The flat set accepts only scalars, text, and handles, and an empty text means that a value was not given. Most programs need the calls that open a session, add an object, inspect it, read its link, close the session, translate an error code, and release strings allocated by the library. These are `pudn_session_open_flat`, `pudn_session_add_flat`, `pudn_session_info`, `pudn_session_share_link`, `pudn_session_close`, `pudn_sdk_error_text`, and `pudn_sdk_free`. Every text the library allocates must be released with `pudn_sdk_free()`, and the complete set of calls is declared in the header.

The program below opens a session that is reachable only from this machine, shares one file, waits for the file to be known, and prints its link. It compiles with `-std=c11 -Wall -Wextra -Werror` and was run against the built library. The reach value `PUDN_REACH_THIS_MACHINE` keeps the example local, and `PUDN_REACH_OPEN` is the value for a session that other computers can reach.

```c
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "pudn_sdk.h"

/* Waits until the object is shared, or gives up after about a minute. */
static int wait_until_shared(pudn_session *session, const char *id) {
  for (int tries = 0; tries < 600; ++tries) {
    pudn_object_info info;
    if (pudn_session_info(session, id, &info) != PUDN_SDK_OK) {
      return -1;
    }
    if (info.state == PUDN_STATE_SEEDING || info.state == PUDN_STATE_PARTIAL) {
      return 0;
    }
    if (info.state == PUDN_STATE_ERROR) {
      return -1;
    }
    struct timespec pause = {0, 100000000L};
    nanosleep(&pause, NULL);
  }
  return -1;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: share <absolute state folder> <absolute file>\n");
    return 2;
  }

  pudn_session *session = NULL;
  int32_t rc = pudn_session_open_flat(argv[1], argv[1], 0, 0, PUDN_REACH_THIS_MACHINE,
                                      "", "", "", &session);
  if (rc != PUDN_SDK_OK) {
    fprintf(stderr, "%s\n", pudn_sdk_error_text(rc));
    return 1;
  }

  char *id = NULL;
  rc = pudn_session_add_flat(session, PUDN_SOURCE_PATH, argv[2], "", 0, 0, "", 0, &id);
  if (rc != PUDN_SDK_OK) {
    fprintf(stderr, "%s\n", pudn_sdk_error_text(rc));
    pudn_session_close(session);
    return 1;
  }

  if (wait_until_shared(session, id) != 0) {
    fprintf(stderr, "the file was not shared\n");
    pudn_sdk_free(id);
    pudn_session_close(session);
    return 1;
  }

  char *link = NULL;
  rc = pudn_session_share_link(session, id, &link);
  if (rc == PUDN_SDK_OK) {
    printf("%s\n", link);
    pudn_sdk_free(link);
  } else {
    fprintf(stderr, "%s\n", pudn_sdk_error_text(rc));
  }

  pudn_sdk_free(id);
  pudn_session_close(session);
  return rc == PUDN_SDK_OK ? 0 : 1;
}
```

The example is compiled and run with the following command, where the folder names stand for the install prefix and for absolute paths on the reader's machine.

```bash
cc -std=c11 -Wall -Wextra -Werror -I <folder>/include share.c -o share \
  -L <folder>/lib -lpudn_sdk -Wl,-rpath,<folder>/lib -lm -pthread
./share /abs/state /abs/movie.mp4
```

The state folder must be absolute and must belong to this session alone. Each call on the session should be made between the open and the close, and the close should happen once.
