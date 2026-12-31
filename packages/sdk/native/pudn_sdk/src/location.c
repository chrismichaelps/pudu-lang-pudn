/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Takes the place out of photos and films. Everything else stays as it is and
 * where it is, because a file is full of offsets that a shorter one would
 * break. A file that cannot be looked through is never called clean.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"
#include "location.h"

#define MAX_PART_BYTES (256u * 1024u * 1024u)
#define MAX_EDIT_BYTES (32u * 1024u * 1024u)
#define MAX_EDITS (1024u * 1024u)
#define MAX_VALUE 256u
#define MAX_WORK (1ull << 30)       /* Steps a made file may cost before it counts as unknown */
#define MAX_BOXES (1024u * 1024u)
#define MAX_DEPTH 64u               /* As deep as folders are published */
#define HEAD_BYTES 256u
#define COMPARE_BYTES 65536u
#define NEAR_BYTES 16u              /* Changes this close are kept as one */
#define TAG_ENTRY 12u
#define GPS_POINTER 0x8825u
#define GPS_LATITUDE 2u
#define GPS_LONGITUDE 4u
#define EDITS_MAGIC "PUDNEDT1"
#define EDITS_HEAD 8u
#define EDIT_HEAD 12u

/* The part of a file that is looked through, changed in memory */
typedef struct {
  uint8_t *d;
  size_t n;
  int found;
  int unknown;
  uint64_t work;
} part;

static int spend(part *p, uint64_t steps) {
  p->work += steps;
  p->unknown |= p->work > MAX_WORK;

  return p->work <= MAX_WORK;
}

static uint32_t big32(const uint8_t *b) {
  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static uint64_t big64(const uint8_t *b) {
  return (uint64_t)big32(b) << 32 | big32(b + 4);
}

static void put_big32(uint8_t *b, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    b[i] = (uint8_t)(v >> (24 - 8 * i));
  }
}

static int all_are(const uint8_t *b, size_t len, uint8_t value) {
  size_t i = 0u;

  while (i < len && b[i] == value) {
    ++i;
  }

  return i == len;
}

/* Where what comes next, at or after from; n when nowhere */
static size_t next_of(const uint8_t *d, size_t n, size_t from, const void *what, size_t len) {
  const uint8_t *hit = from < n ? (const uint8_t *)memmem(d + from, n - from, what, len) : NULL;

  return hit != NULL ? (size_t)(hit - d) : n;
}

/* Tags: lists of facts, in either byte order, behind a small header */

typedef struct {
  uint8_t *d;
  size_t n;
  int little;
} tags;

static uint32_t tag_short(const tags *t, size_t at) {
  return t->little ? t->d[at] | (uint32_t)t->d[at + 1u] << 8 : (uint32_t)t->d[at] << 8 | t->d[at + 1u];
}

static uint32_t tag_long(const tags *t, size_t at) {
  return t->little ? tag_short(t, at) | tag_short(t, at + 2u) << 16 : big32(t->d + at);
}

/* The number of entries of the list there, or -1 when it does not lie within the file */
static int32_t tag_count(const tags *t, uint64_t at) {
  if (at < 8u || at + 2u > t->n) {
    return -1;
  }

  uint32_t count = tag_short(t, (size_t)at);

  return at + 2u + (uint64_t)count * TAG_ENTRY + 4u <= t->n ? (int32_t)count : -1;
}

/* Blank the list there with all it points to; 0 when it names no position */
static int blank_list(part *p, const tags *t, uint64_t at) {
  static const uint8_t TYPE_BYTES[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
  int32_t count = tag_count(t, at);
  int has_position = 0;

  for (int32_t i = 0; i < count; ++i) {
    uint32_t tag = tag_short(t, (size_t)at + 2u + (size_t)i * TAG_ENTRY);

    has_position |= tag == GPS_LATITUDE || tag == GPS_LONGITUDE;
  }

  if (!has_position) {
    return 0;
  }

  for (int32_t i = 0; i < count; ++i) {
    size_t entry = (size_t)at + 2u + (size_t)i * TAG_ENTRY;
    uint32_t type = tag_short(t, entry + 2u);
    uint64_t size = type < sizeof(TYPE_BYTES) ? (uint64_t)TYPE_BYTES[type] * tag_long(t, entry + 4u) : 0u;
    uint64_t value = tag_long(t, entry + 8u);

    if (size > 4u && value + size <= t->n && spend(p, size)) {
      memset(t->d + value, 0, (size_t)size);
    }
  }

  memset(t->d + at, 0, 2u + (size_t)count * TAG_ENTRY + 4u);

  return 1;
}

/* Take the list of the position out of the first one, whose later entries move up */
static void remove_position(part *p, const tags *t) {
  uint64_t first = t->n >= 8u ? tag_long(t, 4u) : 0u;
  int32_t count = tag_count(t, first);

  for (int32_t i = 0; i < count && spend(p, 1u); ++i) {
    size_t entry = (size_t)first + 2u + (size_t)i * TAG_ENTRY;

    if (tag_short(t, entry) != GPS_POINTER) {
      continue;
    }

    if (!blank_list(p, t, tag_long(t, entry + 8u))) {
      return;
    }

    p->found = 1;

    size_t end = (size_t)first + 2u + (size_t)count * TAG_ENTRY + 4u;
    uint32_t left = (uint32_t)count - 1u;

    memmove(t->d + entry, t->d + entry + TAG_ENTRY, end - entry - TAG_ENTRY);
    memset(t->d + end - TAG_ENTRY, 0, TAG_ENTRY);
    t->d[first] = (uint8_t)(t->little ? left : left >> 8);
    t->d[first + 1u] = (uint8_t)(t->little ? left >> 8 : left);

    return;
  }
}

static const uint8_t TAG_HEADS[2][4] = { { 'I', 'I', 42, 0 }, { 'M', 'M', 0, 42 } };

/* Tags carry their own header, whatever file they lie in */
static void clean_tags(part *p) {
  for (int little = 1; little >= 0; --little) {
    const uint8_t *head = TAG_HEADS[little ? 0 : 1];

    for (size_t at = next_of(p->d, p->n, 0u, head, 4u); at < p->n && !p->unknown; at = next_of(p->d, p->n, at + 1u, head, 4u)) {
      tags t = { p->d + at, p->n - at, little };

      remove_position(p, &t);
    }
  }
}

/* The same facts once more, as text: name="value", name='value' or <name>value</name> */

static uint8_t closer_of(uint8_t opener) {
  return opener == '"' || opener == '\'' ? opener : opener == '>' ? '<' : 0u;
}

static void clean_written(part *p) {
  static const char NAME[] = "exif:GPS";

  for (size_t at = next_of(p->d, p->n, 0u, NAME, 8u); at < p->n; at = next_of(p->d, p->n, at + 1u, NAME, 8u)) {
    size_t from = at;

    while (from < p->n && from < at + MAX_VALUE && closer_of(p->d[from]) == 0u) {
      ++from;
    }

    uint8_t closer = from < p->n ? closer_of(p->d[from]) : 0u;
    size_t most = closer == 0u ? 0u : p->n - from - 1u < MAX_VALUE ? p->n - from - 1u : MAX_VALUE;
    const uint8_t *end = most > 0u ? (const uint8_t *)memchr(p->d + from + 1u, closer, most) : NULL;
    size_t len = end != NULL ? (size_t)(end - p->d) - from - 1u : 0u;

    if (!all_are(p->d + from + 1u, len, ' ')) {
      memset(p->d + from + 1u, ' ', len);
      p->found = 1;
    }
  }
}

/* Films: boxes with a length and a kind */

typedef struct {
  size_t at;
  size_t end;
} box;

/* The next box of this kind that fits, its kind at or after *from */
static int next_box(const uint8_t *d, size_t n, size_t *from, const char *kind, box *out) {
  for (size_t at = next_of(d, n, *from, kind, 4u); at < n; at = next_of(d, n, at + 1u, kind, 4u)) {
    uint64_t end = at < 4u ? 0u : (uint64_t)at - 4u + big32(d + at - 4u);

    if (end >= (uint64_t)at + 4u && end <= n) {
      *from = at + 1u;
      *out = (box) { at - 4u, (size_t)end };

      return 1;
    }
  }

  return 0;
}

static void drop_places(part *p) {
  size_t from = 0u;
  box b;

  while (next_box(p->d, p->n, &from, "loci", &b)) {
    memcpy(p->d + b.at + 4u, "free", 4u);
    memset(p->d + b.at + 8u, 0, b.end - b.at - 8u);
    p->found = 1;
  }
}

/* Whether it keeps places among its pictures, where they are not looked for */
static int records_places(part *p) {
  static const char *const KINDS[] = { "gpmd", "camm", "rtmd", "djmd", "dbgi", "gps ", "cmov" };
  static const char *const KEYS[] = { "location", "ISO6709" };
  box b;

  for (size_t i = 0u; i < sizeof(KINDS) / sizeof(KINDS[0]); ++i) {
    size_t from = 0u;

    if (next_box(p->d, p->n, &from, KINDS[i], &b)) {
      return 1;
    }
  }

  size_t from = 0u;

  while (next_box(p->d, p->n, &from, "mebx", &b) && spend(p, b.end - b.at)) {
    for (size_t i = 0u; i < sizeof(KEYS) / sizeof(KEYS[0]); ++i) {
      if (next_of(p->d, b.end, b.at, KEYS[i], strlen(KEYS[i])) < b.end) {
        return 1;
      }
    }
  }

  return 0;
}

static size_t digits(const part *p, size_t at) {
  size_t end = at;

  while (end < p->n && p->d[end] >= '0' && p->d[end] <= '9') {
    ++end;
  }

  return end - at;
}

static int is_sign(const part *p, size_t at) {
  return at < p->n && (p->d[at] == '+' || p->d[at] == '-');
}

/* A sign, digits and perhaps a fraction; returns where it ends, or 0 */
static size_t signed_number(const part *p, size_t at, size_t least, size_t most) {
  size_t count = is_sign(p, at) ? digits(p, at + 1u) : 0u;

  if (count < least || count > most) {
    return 0u;
  }

  at += 1u + count;

  size_t fraction = at < p->n && p->d[at] == '.' ? digits(p, at + 1u) : 0u;

  return fraction > 0u ? at + 1u + fraction : at;
}

/* Latitude, longitude and perhaps height, as in +18.4655-066.1057+012/ */
static void blank_coordinates(part *p) {
  size_t at = 0u;

  while (at < p->n) {
    size_t end = is_sign(p, at) ? signed_number(p, at, 2u, 6u) : 0u;

    end = end > 0u ? signed_number(p, end, 3u, 7u) : 0u;

    size_t height = end > 0u ? signed_number(p, end, 1u, SIZE_MAX) : 0u;

    end = height > 0u ? height : end;

    if (end > 0u && end < p->n && p->d[end] == '/') {
      memset(p->d + at, ' ', end + 1u - at);
      p->found = 1;
      at = end;
    }

    ++at;
  }
}

static void clean_film(part *p) {
  p->unknown |= records_places(p);
  blank_coordinates(p);
  drop_places(p);
  clean_written(p);
  clean_tags(p);
}

static void clean_film_within(part *p, size_t from, size_t to) {
  part film = { p->d + from, to - from, 0, 0, p->work };

  clean_film(&film);
  p->found |= film.found;
  p->unknown |= film.unknown;
  p->work = film.work;
}

/* A photo may hold a film as well, the moment around it */
static void clean_photo(part *p) {
  clean_tags(p);
  clean_written(p);

  size_t next = 0u, from = 0u, to = 0u;
  box b;

  /* Boxes that overlap are looked through as one, so that nothing is read over and over */
  while (next_box(p->d, p->n, &next, "moov", &b)) {
    if (b.at >= to) {
      if (to > 0u) {
        clean_film_within(p, from, to);
      }

      from = b.at;
    }

    to = b.end > to ? b.end : to;
  }

  if (to > 0u) {
    clean_film_within(p, from, to);
  }
}

/* Pictures made of chunks that end in a checksum */

static uint32_t checksum(const uint8_t *b, size_t len) {
  uint32_t sum = 0xFFFFFFFFu;

  for (size_t i = 0u; i < len; ++i) {
    sum ^= b[i];

    for (int bit = 0; bit < 8; ++bit) {
      sum = (sum >> 1) ^ ((sum & 1u) != 0u ? 0xEDB88320u : 0u);
    }
  }

  return sum ^ 0xFFFFFFFFu;
}

/* Words of a picture: a name, a nought and what it says */
static void clean_words(part *p, int may_pack) {
  static const char PACKED[] = "Raw profile type ";
  const uint8_t *nought = p->n > 0u ? (const uint8_t *)memchr(p->d, 0, p->n) : NULL;
  size_t name = nought != NULL ? (size_t)(nought - p->d) : 0u;

  if ((may_pack && name + 1u < p->n && p->d[name + 1u] == 1u) || (name >= sizeof(PACKED) - 1u && memcmp(p->d, PACKED, sizeof(PACKED) - 1u) == 0)) {
    p->unknown = 1;
  } else if (!may_pack && name >= 8u && memcmp(p->d, "exif:GPS", 8u) == 0) {
    if (!all_are(p->d + name + 1u, p->n - name - 1u, ' ')) {
      memset(p->d + name + 1u, ' ', p->n - name - 1u);
      p->found = 1;
    }
  } else {
    clean_written(p);
  }
}

static void clean_plain_words(part *p) { clean_words(p, 0); }

static void clean_long_words(part *p) { clean_words(p, 1); }

static void refuse_packed(part *p) { p->unknown = 1; }

typedef void (*clean_fn)(part *p);

typedef struct {
  char kind[5];
  clean_fn clean;
} chunk_kind;

static const chunk_kind CHUNKS[] = {
  { "eXIf", clean_tags }, { "tEXt", clean_plain_words }, { "iTXt", clean_long_words }, { "zTXt", refuse_packed }
};

/* Only chunks that name places are touched, as each needs a new checksum */
static void clean_chunks(part *p) {
  size_t at = 8u;
  int ended = 0;

  while (at < p->n && !ended) {
    uint64_t end = at + 12u <= p->n ? (uint64_t)at + 8u + big32(p->d + at) : UINT64_MAX - 4u;

    if (end + 4u > p->n) {
      break;
    }

    part body = { p->d + at + 8u, (size_t)end - at - 8u, 0, 0, p->work };

    for (size_t i = 0u; i < sizeof(CHUNKS) / sizeof(CHUNKS[0]); ++i) {
      if (memcmp(p->d + at + 4u, CHUNKS[i].kind, 4u) == 0) {
        CHUNKS[i].clean(&body);
      }
    }

    if (body.found) {
      put_big32(p->d + end, checksum(p->d + at + 4u, (size_t)end - at - 4u));
    }

    p->found |= body.found;
    p->unknown |= body.unknown;
    p->work = body.work;
    ended = memcmp(p->d + at + 4u, "IEND", 4u) == 0;
    at = (size_t)end + 4u;
  }

  p->unknown |= !ended || at != p->n;
}

/* What was changed, kept apart from the file */

static int add_edit(sdk_edits *e, uint64_t at, const uint8_t *bytes, size_t len) {
  location_edit *last = e->count > 0u ? &e->list[e->count - 1u] : NULL;
  int joins = last != NULL && last->at + last->len == at;

  if (e->used + len > MAX_EDIT_BYTES || (!joins && e->count == MAX_EDITS)) {
    return 0;
  }

  if (e->used + len > e->room) {
    size_t room = e->room * 2u > e->used + len ? e->room * 2u : e->used + len + 256u;
    uint8_t *grown = (uint8_t *)realloc(e->bytes, room);

    if (grown == NULL) {
      return 0;
    }

    e->bytes = grown;
    e->room = room;
  }

  if (!joins && e->count == e->cap) {
    uint32_t cap = e->cap == 0u ? 8u : e->cap * 2u;
    location_edit *grown = (location_edit *)realloc(e->list, (size_t)cap * sizeof(*grown));

    if (grown == NULL) {
      return 0;
    }

    e->list = grown;
    e->cap = cap;
  }

  if (joins) {
    e->list[e->count - 1u].len += (uint32_t)len;
  } else {
    e->list[e->count++] = (location_edit) { at, (uint32_t)len, (uint32_t)e->used };
  }

  memcpy(e->bytes + e->used, bytes, len);
  e->used += len;

  return 1;
}

static int32_t read_at(const location_source *s, uint64_t at, uint8_t *out, size_t len) {
  if (at > s->size || len > s->size - at) {
    return PUDN_SDK_ERR_IO;
  }

  if (s->data != NULL) {
    memcpy(out, s->data + at, len);

    return PUDN_SDK_OK;
  }

  while (len > 0u) {
    ssize_t n = pread(s->fd, out, len, (off_t)at);

    if (n < 0 && errno == EINTR) {
      continue;
    }

    if (n <= 0) {
      return PUDN_SDK_ERR_IO;
    }

    out += n;
    at += (uint64_t)n;
    len -= (size_t)n;
  }

  return PUDN_SDK_OK;
}

/* Read the file once more beside what became of it, and keep every difference */
static int32_t keep_changes(const location_source *s, uint64_t at, const part *p, uint64_t offset, sdk_edits *edits) {
  uint8_t *was = (uint8_t *)malloc(COMPARE_BYTES);
  int32_t rc = was != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_OOM;

  for (size_t done = 0u; rc == PUDN_SDK_OK && done < p->n;) {
    size_t len = p->n - done < COMPARE_BYTES ? p->n - done : COMPARE_BYTES;
    const uint8_t *now = p->d + done;

    rc = read_at(s, at + done, was, len);

    if (rc == PUDN_SDK_OK && memcmp(was, now, len) != 0) {
      for (size_t i = 0u; rc == PUDN_SDK_OK && i < len;) {
        if (was[i] == now[i]) {
          ++i;
          continue;
        }

        size_t end = i + 1u;

        for (size_t j = end; j < len && j < end + NEAR_BYTES; ++j) {
          end = was[j] != now[j] ? j + 1u : end;
        }

        rc = add_edit(edits, offset + at + done + i, now + i, end - i) ? PUDN_SDK_OK : PUDN_SDK_ERR_LIMIT;
        i = end;
      }
    }

    done += len;
  }

  free(was);

  return rc;
}

typedef struct {
  const location_source *source;
  uint64_t offset;
  sdk_edits *edits;
  int found;
  int unknown;
} looking;

static int32_t look_at_part(looking *l, uint64_t at, uint64_t size, clean_fn clean) {
  if (size > MAX_PART_BYTES) {
    l->unknown = 1;

    return PUDN_SDK_OK;
  }

  part p = { (uint8_t *)malloc((size_t)size + 1u), (size_t)size, 0, 0, 0u };
  int32_t rc = p.d != NULL ? read_at(l->source, at, p.d, p.n) : PUDN_SDK_ERR_OOM;

  if (rc == PUDN_SDK_OK) {
    clean(&p);
    l->found |= p.found;
    l->unknown |= p.unknown;
    rc = p.found ? keep_changes(l->source, at, &p, l->offset, l->edits) : PUDN_SDK_OK;
  }

  free(p.d);

  return rc;
}

static int32_t look_at_photo(looking *l) { return look_at_part(l, 0u, l->source->size, clean_photo); }

static int32_t look_at_chunks(looking *l) { return look_at_part(l, 0u, l->source->size, clean_chunks); }

/* The parts of a film that describe it. They may lie behind gigabytes of pictures */
static int32_t look_at_film(looking *l) {
  static const char *const DESCRIBING[] = { "moov", "meta", "uuid", "udta" };
  uint64_t size = l->source->size;
  uint32_t parts = 0u, boxes = 0u;
  int32_t rc = PUDN_SDK_OK;
  uint64_t at = 0u;

  for (; rc == PUDN_SDK_OK && at + 8u <= size; ++boxes) {
    uint8_t head[16];
    size_t got = size - at < sizeof(head) ? (size_t)(size - at) : sizeof(head);

    rc = read_at(l->source, at, head, got);

    if (rc != PUDN_SDK_OK) {
      break;
    }

    uint32_t brief = big32(head);
    uint64_t len = brief == 1u && got == sizeof(head) ? big64(head + 8) : brief == 0u ? size - at : brief;

    if (len < 8u || len > size - at || boxes == MAX_BOXES) {
      l->unknown = 1;

      return PUDN_SDK_OK;
    }

    for (size_t i = 0u; rc == PUDN_SDK_OK && i < sizeof(DESCRIBING) / sizeof(DESCRIBING[0]); ++i) {
      if (memcmp(head + 4, DESCRIBING[i], 4u) == 0) {
        ++parts;
        rc = look_at_part(l, at, len, clean_film);
      }
    }

    at += len;
  }

  l->unknown |= parts == 0u;

  return rc;
}

/* Which kind of file it is, by its first bytes */

static int is_box_file(const uint8_t *h, size_t n) { return n >= 8u && memcmp(h + 4, "ftyp", 4u) == 0; }

static int is_photo_box(const uint8_t *h, size_t n) {
  static const char BRANDS[][5] = { "heic", "heix", "heim", "heis", "mif1", "msf1", "avif" };
  size_t end = is_box_file(h, n) ? big32(h) : 0u;

  end = end < n ? end : n;

  for (size_t at = 8u; at + 4u <= end; at += 4u) {
    for (size_t i = 0u; at != 12u && i < sizeof(BRANDS) / sizeof(BRANDS[0]); ++i) {
      if (memcmp(h + at, BRANDS[i], 4u) == 0) {
        return 1;
      }
    }
  }

  return 0;
}

static int is_film(const uint8_t *h, size_t n) { return is_box_file(h, n) && !is_photo_box(h, n); }

static int is_chunked(const uint8_t *h, size_t n) { return n >= 4u && memcmp(h, "\x89PNG", 4u) == 0; }

static int is_photo(const uint8_t *h, size_t n) {
  return is_photo_box(h, n) || (n >= 3u && memcmp(h, "\xFF\xD8\xFF", 3u) == 0) ||
         (n >= 4u && (memcmp(h, TAG_HEADS[0], 4u) == 0 || memcmp(h, TAG_HEADS[1], 4u) == 0)) ||
         (n >= 12u && memcmp(h, "RIFF", 4u) == 0 && memcmp(h + 8, "WEBP", 4u) == 0);
}

typedef struct {
  int (*fits)(const uint8_t *head, size_t len);
  int32_t (*look)(looking *l);
} reader_kind;

/* Factory for how each kind of file is looked through; the first that fits is taken */
static const reader_kind READERS[] = {
  { is_film, look_at_film }, { is_chunked, look_at_chunks }, { is_photo, look_at_photo }
};

static int shows_something(const uint8_t *head, size_t len, const char *name) {
  pudn_media_info info;

  return pudn_media_probe_buf(head, len, name, &info) == PUDN_PLAYER_OK &&
         (strncmp(info.mime_type, "image/", 6u) == 0 || strncmp(info.mime_type, "video/", 6u) == 0);
}

/*
 * NAME
 *      sdk_location_look - find the place a photo or film was taken at
 *
 * DESCRIPTION
 *      Reads JPEG, HEIC, AVIF, TIFF, PNG, WebP, MP4 and QuickTime files, and
 *      adds to edits what takes the place out, for a file whose bytes begin at
 *      offset within its object. Other pictures and films are unknown, as are
 *      those too large or too broken to look through. Files of other kinds
 *      name no place.
 */
int32_t sdk_location_look(const location_source *source, const char *name, uint64_t offset, sdk_edits *edits, location_finding *finding) {
  uint8_t head[HEAD_BYTES];
  size_t len = source->size < sizeof(head) ? (size_t)source->size : sizeof(head);
  looking l = { source, offset, edits, 0, 0 };
  uint32_t count = edits->count;
  size_t used = edits->used;
  int32_t rc = read_at(source, 0u, head, len);
  size_t kinds = sizeof(READERS) / sizeof(READERS[0]);
  size_t i = 0u;

  while (i < kinds && !READERS[i].fits(head, len)) {
    ++i;
  }

  if (rc == PUDN_SDK_OK && i < kinds) {
    rc = READERS[i].look(&l);
  } else if (rc == PUDN_SDK_OK) {
    l.unknown = len > 0u && shows_something(head, len, name);
  }

  if (rc == PUDN_SDK_ERR_LIMIT) { /* More to change than is ever true of a camera */
    l.unknown = 1;
    rc = PUDN_SDK_OK;
    edits->count = count;
    edits->used = used;
  }

  *finding = l.unknown ? LOCATION_UNKNOWN : l.found ? LOCATION_FOUND : LOCATION_NONE;

  return rc;
}

static int32_t survey_file(const char *path, location_told_fn told, void *user) {
  sdk_edits edits = { NULL, 0u, 0u, NULL, 0u, 0u };
  location_finding finding = LOCATION_UNKNOWN;
  struct stat st;
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  int32_t rc = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;

  if (rc == PUDN_SDK_OK) {
    location_source source = { fd, NULL, (uint64_t)st.st_size };

    rc = sdk_location_look(&source, path, 0u, &edits, &finding);
  }

  if (fd >= 0) {
    close(fd);
  }

  free(edits.list);
  free(edits.bytes);

  return rc == PUDN_SDK_OK ? told(user, path, finding) : rc;
}

static int32_t survey(const char *path, uint32_t depth, location_told_fn told, void *user) {
  struct stat st;

  if (depth >= MAX_DEPTH || lstat(path, &st) != 0) {
    return PUDN_SDK_ERR_IO;
  }

  if (!S_ISDIR(st.st_mode)) {
    return S_ISREG(st.st_mode) ? survey_file(path, told, user) : PUDN_SDK_OK;
  }

  DIR *dir = opendir(path);
  int32_t rc = dir != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;

  for (struct dirent *e = dir != NULL ? readdir(dir) : NULL; rc == PUDN_SDK_OK && e != NULL; e = readdir(dir)) {
    if (e->d_name[0] != '.') { /* Hidden files are not published either */
      char *child = sdk_join(path, e->d_name);

      rc = child != NULL ? survey(child, depth + 1u, told, user) : PUDN_SDK_ERR_OOM;
      free(child);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }

  return rc;
}

/* Look through a file, or every file of a folder that would be published, and tell what was found */
int32_t sdk_location_survey(const char *path, location_told_fn told, void *user) {
  char *real = realpath(path, NULL);
  int32_t rc = real != NULL ? survey(real, 0u, told, user) : PUDN_SDK_ERR_IO;

  free(real);

  return rc;
}

/* Lay the edits over bytes that begin at offset within the object */
void sdk_edits_apply(const sdk_edits *e, uint64_t offset, uint8_t *data, size_t len) {
  uint32_t low = 0u;
  uint32_t high = e != NULL ? e->count : 0u;

  while (low < high) { /* The first one that ends after the offset */
    uint32_t middle = low + (high - low) / 2u;

    if (e->list[middle].at + e->list[middle].len <= offset) {
      low = middle + 1u;
    } else {
      high = middle;
    }
  }

  for (uint32_t i = low; e != NULL && i < e->count && e->list[i].at < offset + len; ++i) {
    const location_edit *one = &e->list[i];
    uint64_t from = one->at > offset ? one->at : offset;
    uint64_t to = one->at + one->len < offset + len ? one->at + one->len : offset + len;

    memcpy(data + (from - offset), e->bytes + one->from + (from - one->at), (size_t)(to - from));
  }
}

void sdk_edits_free(sdk_edits *e) {
  if (e != NULL) {
    free(e->list);
    free(e->bytes);
    free(e);
  }
}

/* On disk each edit is its place in eight bytes, its length in four, and its bytes */
int32_t sdk_edits_save(const sdk_edits *e, const char *path) {
  size_t len = EDITS_HEAD + (size_t)e->count * EDIT_HEAD + e->used;
  uint8_t *out = (uint8_t *)malloc(len);

  if (out == NULL) {
    return PUDN_SDK_ERR_OOM;
  }

  memcpy(out, EDITS_MAGIC, EDITS_HEAD);

  uint8_t *p = out + EDITS_HEAD;

  for (uint32_t i = 0u; i < e->count; ++i) {
    put_big32(p, (uint32_t)(e->list[i].at >> 32));
    put_big32(p + 4, (uint32_t)e->list[i].at);
    put_big32(p + 8, e->list[i].len);
    memcpy(p + EDIT_HEAD, e->bytes + e->list[i].from, e->list[i].len);
    p += EDIT_HEAD + e->list[i].len;
  }

  int32_t rc = pudn_write_file_atomic(path, out, len, 0600u);

  free(out);

  return rc;
}

static int32_t parse_edits(const uint8_t *b, size_t len, uint64_t total, sdk_edits *e) {
  if (len < EDITS_HEAD || memcmp(b, EDITS_MAGIC, EDITS_HEAD) != 0) {
    return PUDN_SDK_ERR_INTEGRITY;
  }

  uint64_t free_at = 0u;

  for (size_t at = EDITS_HEAD; at < len;) {
    if (len - at < EDIT_HEAD) {
      return PUDN_SDK_ERR_INTEGRITY;
    }

    uint64_t where = big64(b + at);
    uint32_t size = big32(b + at + 8u);

    at += EDIT_HEAD;

    if (size == 0u || size > len - at || where < free_at || where > total || size > total - where) {
      return PUDN_SDK_ERR_INTEGRITY;
    }

    if (!add_edit(e, where, b + at, size)) {
      return PUDN_SDK_ERR_OOM;
    }

    free_at = where + size;
    at += size;
  }

  return PUDN_SDK_OK;
}

int32_t sdk_edits_load(const char *path, uint64_t total, sdk_edits **out) {
  struct stat st;
  const uint64_t most = EDITS_HEAD + (uint64_t)MAX_EDITS * EDIT_HEAD + MAX_EDIT_BYTES;
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  int32_t rc = fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size <= most ? PUDN_SDK_OK : PUDN_SDK_ERR_IO;
  uint8_t *data = rc == PUDN_SDK_OK ? (uint8_t *)malloc((size_t)st.st_size) : NULL;
  sdk_edits *e = (sdk_edits *)calloc(1u, sizeof(*e));

  if (rc == PUDN_SDK_OK) {
    location_source file = { fd, NULL, (uint64_t)st.st_size };

    rc = data == NULL || e == NULL ? PUDN_SDK_ERR_OOM : read_at(&file, 0u, data, (size_t)st.st_size);
    rc = rc == PUDN_SDK_OK ? parse_edits(data, (size_t)st.st_size, total, e) : rc;
  }

  if (fd >= 0) {
    close(fd);
  }

  free(data);

  if (rc != PUDN_SDK_OK) {
    sdk_edits_free(e);
    e = NULL;
  }

  *out = e;

  return rc;
}

static const char *const NAMES[] = {
  [PUDN_LOCATION_KEEP] = "keep", [PUDN_LOCATION_REMOVE] = "remove", [PUDN_LOCATION_TRY] = "try"
};

int32_t sdk_location_named(const char *name) {
  int32_t i = (int32_t)(sizeof(NAMES) / sizeof(NAMES[0])) - 1;

  while (i >= 0 && strcmp(NAMES[i], name) != 0) {
    --i;
  }

  return i;
}

int32_t sdk_location_asked(const pudn_json_doc *doc, const pudn_json_node *request) {
  const pudn_json_node *asked = pudn_json_get(doc, request, "location");

  if (asked == NULL) {
    return PUDN_LOCATION_KEEP;
  }

  return asked->kind == PUDN_JSON_STRING ? sdk_location_named(asked->text) : -1;
}

const char *sdk_location_name(int32_t location) {
  return NAMES[location];
}
