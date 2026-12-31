/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Made photos and films with a place in them. The place must not reach anybody,
 * all the rest must, and the files on disk must stay as they were.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"

#define WAIT_MS 60000u
#define ROOM 4096u

static char g_root[512];
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { \
  fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

typedef struct {
  uint8_t d[ROOM];
  size_t n;
} made;

static void put(made *m, const void *bytes, size_t len) {
  CHECK(m->n + len <= ROOM);
  memcpy(m->d + m->n, bytes, len);
  m->n += len;
}

static void put_text(made *m, const char *text) { put(m, text, strlen(text)); }

static void put_size(made *m, uint32_t size) {
  uint8_t b[4] = { (uint8_t)(size >> 24), (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size };

  put(m, b, 4u);
}

static void set_number(uint8_t *at, uint32_t value, int bytes, int little) {
  for (int i = 0; i < bytes; ++i) {
    at[little ? i : bytes - 1 - i] = (uint8_t)(value >> (8 * i));
  }
}

static void set_entry(uint8_t *t, size_t at, uint32_t tag, uint32_t type, uint32_t count, uint32_t value, int little) {
  set_number(t + at, tag, 2, little);
  set_number(t + at + 2u, type, 2, little);
  set_number(t + at + 4u, count, 4, little);
  set_number(t + at + 8u, value, type == 3u ? 2 : 4, little);
}

/* Tags as a camera writes them: a camera name, the list of the position, and which way is up */
static void put_tags(made *m, int little, int has_place) {
  uint8_t t[200] = { 0 };

  memcpy(t, little ? "II" : "MM", 2u);
  set_number(t + 2, 42u, 2, little);
  set_number(t + 4, 8u, 4, little);
  set_number(t + 8, 3u, 2, little);
  set_entry(t, 10u, 0x0110u, 2u, 8u, 60u, little);
  set_entry(t, 22u, has_place ? 0x8825u : 0x0131u, 4u, 1u, 80u, little);
  set_entry(t, 34u, 0x0112u, 3u, 1u, 6u, little);
  memcpy(t + 60, "Camera1", 8u);

  if (has_place) {
    set_number(t + 80, 2u, 2, little);
    set_entry(t, 82u, 2u, 5u, 3u, 130u, little);
    set_entry(t, 94u, 4u, 5u, 3u, 154u, little);
    memset(t + 130, 0x77, 48u);
  }

  put(m, t, sizeof(t));
}

static void put_photo(made *m, int little, int has_place, const char *written) {
  put(m, "\xFF\xD8\xFF\xE1\0\xD0" "Exif\0\0", 12u);
  put_tags(m, little, has_place);
  put_text(m, written);
  put(m, "\xFF\xDA" "the picture itself\xFF\xD9", 22u);
}

static size_t open_box(made *m, const char *kind) {
  size_t at = m->n;

  put_size(m, 0u);
  put(m, kind, 4u);

  return at;
}

static void close_box(made *m, size_t at) { set_number(m->d + at, (uint32_t)(m->n - at), 4, 0); }

static void put_box(made *m, const char *kind, const char *body) {
  size_t at = open_box(m, kind);

  put_text(m, body);
  close_box(m, at);
}

static uint32_t sum_of(const uint8_t *b, size_t len) {
  uint32_t sum = 0xFFFFFFFFu;

  for (size_t i = 0u; i < len * 8u; ++i) {
    sum ^= i % 8u == 0u ? b[i / 8u] : 0u;
    sum = sum >> 1 ^ (sum & 1u ? 0xEDB88320u : 0u);
  }

  return ~sum;
}

static void put_chunk(made *m, const char *kind, const void *body, size_t len) {
  size_t at = m->n;

  put_size(m, (uint32_t)len);
  put(m, kind, 4u);
  put(m, body, len);
  put_size(m, sum_of(m->d + at + 4u, len + 4u));
}

static int has(const made *m, const char *text) { return memmem(m->d, m->n, text, strlen(text)) != NULL; }

/* Look, and leave in the file what others would get */
static location_finding look(made *m, const char *name) {
  sdk_edits edits = { NULL, 0u, 0u, NULL, 0u, 0u };
  location_source source = { -1, m->d, m->n };
  location_finding finding = LOCATION_UNKNOWN;
  made was = *m;

  CHECK(sdk_location_look(&source, name, 1000u, &edits, &finding) == PUDN_SDK_OK);

  /* In pieces of any size it is the same as at once */
  sdk_edits_apply(&edits, 1000u, m->d, m->n);

  for (size_t at = 0u, step = 1u; at < was.n; at += step, step = step % 13u + 1u) {
    sdk_edits_apply(&edits, 1000u + at, was.d + at, step < was.n - at ? step : was.n - at);
  }

  CHECK(memcmp(was.d, m->d, m->n) == 0);
  free(edits.list);
  free(edits.bytes);

  return finding;
}

static void test_photos(void) {
  for (int little = 0; little < 2; ++little) {
    made m = { { 0 }, 0u };

    put_photo(&m, little, 1, "<a exif:GPSLatitude=\"18,27.5N\" tiff:Make=\"Camera\"><exif:GPSLongitude>66,6.3W</exif:GPSLongitude>");
    CHECK(look(&m, "a.jpg") == LOCATION_FOUND);

    const uint8_t *t = m.d + 12;

    CHECK(t[little ? 8 : 9] == 2u && t[little ? 22 : 23] == 0x12u && t[little ? 30 : 31] == 6u); /* Still knows which way is up */
    CHECK(memcmp(t + 60, "Camera1", 8u) == 0 && !has(&m, "\x77") && !has(&m, "18,27") && !has(&m, "66,6"));
    CHECK(has(&m, "tiff:Make=\"Camera\"") && has(&m, "</exif:GPSLongitude>") && has(&m, "the picture itself"));
    CHECK(look(&m, "a.jpg") == LOCATION_NONE);
  }

  made living = { { 0 }, 0u };

  put_photo(&living, 1, 0, "");

  size_t moov = open_box(&living, "moov");

  put_box(&living, "loci", "Home");
  put_box(&living, "\xA9xyz", "+18.4655-066.1057+012.000/");
  close_box(&living, moov);
  CHECK(look(&living, "a.jpg") == LOCATION_FOUND && !has(&living, "Home") && !has(&living, "18.4655"));
}

static void test_films(void) {
  made m = { { 0 }, 0u };

  put_box(&m, "ftyp", "isom");
  put_box(&m, "mdat", "frames that look like +18.4655-066.1057/");

  size_t moov = open_box(&m, "moov");

  put_box(&m, "\xA9xyz", "+18.4655-066.1057/");
  close_box(&m, moov);
  CHECK(look(&m, "a.mp4") == LOCATION_FOUND);

  const uint8_t *first = (const uint8_t *)memmem(m.d, m.n, "+18.4655", 8u);

  CHECK(first != NULL && memmem(first + 8, m.n - (size_t)(first + 8 - m.d), "+18.4655", 8u) == NULL);

  static const char *const MOVING[] = { "gpmd", "camm", "cmov" };

  for (size_t i = 0u; i < 5u; ++i) {
    made one = { { 0 }, 0u };

    put_box(&one, "ftyp", "isom");
    moov = open_box(&one, "moov");
    put_box(&one, i < 3u ? MOVING[i] : "mebx", i == 3u ? "video-orientation" : "example.location.ISO6709");
    close_box(&one, moov);
    CHECK(look(&one, "a.mp4") == (i == 3u ? LOCATION_NONE : LOCATION_UNKNOWN));
  }
}

static void put_png(made *m) {
  made tags = { { 0 }, 0u };

  put_tags(&tags, 1, 1);
  put(m, "\x89PNG\r\n\x1A\n", 8u);
  put_chunk(m, "eXIf", tags.d, tags.n);
}

static void test_pictures_in_chunks(void) {
  made m = { { 0 }, 0u };

  put_png(&m);
  put_chunk(&m, "tEXt", "exif:GPSLatitude\0" "18/1", 21u);
  put_chunk(&m, "tEXt", "Title\0Beach", 11u);

  made cut = m;

  put_chunk(&m, "IEND", "", 0u);

  made longer = m;

  CHECK(look(&m, "a.png") == LOCATION_FOUND && !has(&m, "18/1") && has(&m, "Beach") && !has(&m, "\x77"));

  for (size_t at = 8u; at < m.n;) {
    size_t len = (size_t)m.d[at + 2u] << 8 | m.d[at + 3u];
    uint8_t sum[4];

    set_number(sum, sum_of(m.d + at + 4u, len + 4u), 4, 0);
    CHECK(memcmp(sum, m.d + at + 8u + len, 4u) == 0);
    at += len + 12u;
  }

  CHECK(look(&cut, "a.png") == LOCATION_UNKNOWN);
  put_text(&longer, "x");
  CHECK(look(&longer, "a.png") == LOCATION_UNKNOWN);

  made packed = { { 0 }, 0u };

  put_png(&packed);
  put_chunk(&packed, "tEXt", "Raw profile type exif\0" "4d4d", 26u);
  put_chunk(&packed, "IEND", "", 0u);
  CHECK(look(&packed, "a.png") == LOCATION_UNKNOWN);
}

static void test_others(void) {
  static const struct { const char *text; const char *name; location_finding finding; } FILES[] = {
    { "", "a.jpg", LOCATION_NONE }, { "just words exif:GPSLatitude=\"1\"", "a.txt", LOCATION_NONE }, { "GIF89a...", "a.gif", LOCATION_UNKNOWN },
    { "RIFF....AVI LIST", "a.avi", LOCATION_UNKNOWN }, { "\x1A\x45\xDF\xA3 matroska", "a.mkv", LOCATION_UNKNOWN },
    { "const a: number = 1;", "a.ts", LOCATION_NONE }, { "%PDF-1.7", "a.pdf", LOCATION_NONE }
  };

  for (size_t i = 0u; i < sizeof(FILES) / sizeof(FILES[0]); ++i) {
    made m = { { 0 }, 0u };

    put_text(&m, FILES[i].text);

    location_finding found = look(&m, FILES[i].name);

    if (found != FILES[i].finding) {
      fprintf(stderr, "%s: %d\n", FILES[i].name, (int)found);
    }

    CHECK(found == FILES[i].finding);
  }
}

/* Whole sessions */

static char *at(const char *leaf) {
  char *path = sdk_join(g_root, leaf);

  CHECK(path != NULL);

  return path;
}

static void keep(const char *leaf, const made *m) {
  char *path = at(leaf);

  CHECK(pudn_write_file_atomic(path, m->d, m->n, 0644u) == PUDN_PLAYER_OK);
  free(path);
}

static made read_back(const char *path) {
  made m = { { 0 }, 0u };
  FILE *fp = fopen(path, "rb");

  CHECK(fp != NULL);
  m.n = fread(m.d, 1u, ROOM, fp);
  fclose(fp);

  return m;
}

static pudn_session *start(const char *name) {
  char leaf[64];
  pudn_session *s = NULL;

  snprintf(leaf, sizeof(leaf), "%s-state", name);

  char *state = at(leaf);

  snprintf(leaf, sizeof(leaf), "%s-downloads", name);

  char *downloads = at(leaf);
  pudn_session_options options = { state, downloads, 0u, 0u, 1, 1, NULL, NULL, 0u, 0u, NULL };

  CHECK(pudn_session_open(&options, &s) == PUDN_SDK_OK);
  free(state);
  free(downloads);

  return s;
}

static pudn_object_info settled(pudn_session *s, const char *id) {
  pudn_object_info info;
  uint64_t deadline = sdk_now_ms() + WAIT_MS;

  do {
    usleep(10000);
    CHECK(pudn_session_info(s, id, &info) == PUDN_SDK_OK);
  } while (info.state != PUDN_STATE_SEEDING && info.state != PUDN_STATE_ERROR && sdk_now_ms() < deadline);

  return info;
}

static pudn_object_info share(pudn_session *s, const char *leaf, int32_t location, char id[PUDN_SDK_ID_BYTES]) {
  pudn_add_options options = { NULL, 0u, 0, NULL, 0, location };
  char *path = at(leaf);

  CHECK(pudn_session_add_path(s, path, &options, id) == PUDN_SDK_OK);
  free(path);

  return settled(s, id);
}

static char *edits_of(const char *id) {
  char leaf[96];

  snprintf(leaf, sizeof(leaf), "giver-state/descriptors/%s.edits", id);

  return at(leaf);
}

static void test_sessions(void) {
  char id[PUDN_SDK_ID_BYTES], same[PUDN_SDK_ID_BYTES], whole[PUDN_SDK_ID_BYTES], got[PUDN_SDK_ID_BYTES];
  made photo = { { 0 }, 0u };
  made gif = { { 0 }, 0u };
  char *link = NULL;
  char *path = NULL;

  put_photo(&photo, 1, 1, "");
  put_text(&gif, "GIF89a...");

  char *folder = at("trip/day");

  CHECK(sdk_make_folder(folder) == PUDN_SDK_OK);
  free(folder);
  keep("trip/a.jpg", &photo);
  keep("trip/day/b.jpg", &photo);

  pudn_session *a = start("giver");
  pudn_object_info info = share(a, "trip", PUDN_LOCATION_REMOVE, id);

  CHECK(info.state == PUDN_STATE_SEEDING && info.cleaned_files == 2u && info.unchecked_files == 0u && info.location == PUDN_LOCATION_REMOVE);
  (void)share(a, "trip", PUDN_LOCATION_REMOVE, same);
  CHECK(strcmp(id, same) == 0);
  info = share(a, "trip", PUDN_LOCATION_KEEP, whole);
  CHECK(strcmp(id, whole) != 0 && info.cleaned_files == 0u);

  /* The edits outlive a restart, and what arrives has no place in it */
  pudn_session_close(a);
  a = start("giver");
  info = settled(a, id);
  CHECK(info.state == PUDN_STATE_SEEDING && info.cleaned_files == 2u);

  pudn_session *b = start("taker");

  CHECK(pudn_session_share_link(a, id, &link) == PUDN_SDK_OK && pudn_session_add_link(b, link, NULL, got) == PUDN_SDK_OK);
  CHECK(settled(b, got).state == PUDN_STATE_SEEDING);

  char *landed = at("taker-downloads/trip/day/b.jpg");
  made after = read_back(landed);

  CHECK(after.n == photo.n && !has(&after, "\x77") && has(&after, "Camera1"));

  char *mine = at("trip/day/b.jpg");

  after = read_back(mine);
  CHECK(after.n == photo.n && memcmp(after.d, photo.d, photo.n) == 0);
  free(landed);
  free(mine);
  pudn_sdk_free(link);

  /* Without its edits an object gives nothing, rather than the place */
  pudn_session_close(a);
  path = edits_of(id);
  CHECK(unlink(path) == 0);
  a = start("giver");

  uint8_t bytes[16];

  (void)settled(a, id);
  CHECK(pudn_session_read(a, id, 0u, sizeof(bytes), bytes) != PUDN_SDK_OK);
  CHECK(settled(a, id).state == PUDN_STATE_ERROR);
  free(path);

  /* What cannot be checked stops, unless the person said it may go */
  keep("trip/day/c.gif", &gif);
  info = share(a, "trip", PUDN_LOCATION_REMOVE, same);
  CHECK(info.state == PUDN_STATE_ERROR && info.unchecked_files == 1u && strstr(info.error, "day/c.gif") != NULL);
  info = share(a, "trip", PUDN_LOCATION_TRY, same);
  CHECK(info.state == PUDN_STATE_SEEDING && info.cleaned_files == 2u && info.unchecked_files == 1u);
  path = edits_of(same);
  CHECK(access(path, F_OK) == 0 && pudn_session_remove(a, same, 1) == PUDN_SDK_OK && access(path, F_OK) != 0);
  free(path);

  pudn_add_options wrong = { NULL, 0u, 0, NULL, 0, 3 };

  path = at("trip");
  CHECK(pudn_session_add_path(a, path, &wrong, same) == PUDN_SDK_ERR_ARG);
  free(path);
  pudn_session_close(a);
  pudn_session_close(b);
}

static void test_edits_on_disk(void) {
  static const struct { const char *bytes; size_t len; int good; } FILES[] = {
    { "PUDNEDT1", 8u, 1 }, { "PUDNEDT1\0\0\0\0\0\0\0\2\0\0\0\1x", 21u, 1 }, { "PUDNEDT2", 8u, 0 }, { "PUDN", 4u, 0 },
    { "PUDNEDT1\0\0\0\0\0\0\0\2\0\0\0\2x", 21u, 0 }, { "PUDNEDT1\0\0\0\0\0\0\0\144\0\0\0\1x", 21u, 0 },
    { "PUDNEDT1\0\0\0\0\0\0\0\2\0\0\0\0", 20u, 0 },
    { "PUDNEDT1\0\0\0\0\0\0\0\2\0\0\0\1x\0\0\0\0\0\0\0\2\0\0\0\1y", 34u, 0 }
  };
  char *path = at("some.edits");

  for (size_t i = 0u; i < sizeof(FILES) / sizeof(FILES[0]); ++i) {
    sdk_edits *edits = NULL;

    CHECK(pudn_write_file_atomic(path, FILES[i].bytes, FILES[i].len, 0600u) == PUDN_PLAYER_OK);
    CHECK((sdk_edits_load(path, 100u, &edits) == PUDN_SDK_OK) == FILES[i].good && (edits != NULL) == FILES[i].good);
    sdk_edits_free(edits);
  }

  free(path);
}

int main(int argc, char **argv) {
  CHECK(argc == 2);
  snprintf(g_root, sizeof(g_root), "%s", argv[1]);
  test_photos();
  test_films();
  test_pictures_in_chunks();
  test_others();
  test_edits_on_disk();
  test_sessions();
  printf("%d checks passed\n", g_checks);

  return 0;
}
