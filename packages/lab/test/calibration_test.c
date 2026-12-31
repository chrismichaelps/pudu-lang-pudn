/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Whether the network that a scenario describes is the one it gets. Every
 * condition is held against a value that follows from its definition and not
 * from the code that imitates it, first in the model and then on real sockets.
 *
 * Usage: calibration_test [PART]
 */
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "real.h"

static uint32_t g_rows = 0u;
static uint32_t g_failed = 0u;

/* One line of the table: what the definition says, what came out, and how far apart they may be */
static void row(const char *what, double wanted, double measured, double slack, const char *unit) {
  int ok = fabs(measured - wanted) <= slack;

  ++g_rows;
  g_failed += (uint32_t)!ok;
  printf("  [%s] %-58s %14.4f %14.4f %10.4f  %s\n", ok ? "OK" : "FAIL", what, wanted, measured, slack, unit);
}

/* Lines of the model */

#define FLOWS_NEW 0
#define FLOWS_ONE 1

typedef struct {
  uint32_t sent, lost, twice, late, overtaken, bursts, burst_packets;
  uint64_t last;
  double delay, delay_square, least, most;
  line_counts counts;
} outcome;

/* Sends equal messages at equal times. With FLOWS_NEW each has a line of its own, as a datagram has. */
static outcome send_flow(const lab_link *link, uint32_t messages, uint64_t bytes, uint64_t gap, int reliable, int flows, uint64_t seed) {
  outcome o;
  line_state kept;
  lab_random random = lab_random_from(seed, "calibration");
  uint64_t *arrivals = (uint64_t *)lab_alloc(messages, sizeof(uint64_t));
  uint64_t sender = 0u;
  int in_burst = 0;

  memset(&o, 0, sizeof(o));
  memset(&kept, 0, sizeof(kept));
  o.least = 1e18;

  for (uint32_t i = 0u; i < messages; ++i) {
    line_state fresh;
    uint64_t now = LAB_SECOND + i * gap;

    memset(&fresh, 0, sizeof(fresh));

    transit t = line_send(link, flows == FLOWS_NEW ? &fresh : &kept, now, bytes, &sender, 0u, reliable, &random, &o.counts);

    o.sent++;
    o.twice += t.twice;
    o.late += t.late;

    if (t.lost) {
      o.lost++;
      o.bursts += (uint32_t)!in_burst;
      o.burst_packets++;
      in_burst = 1;
      continue;
    }

    in_burst = 0;

    double delay = (double)(t.arrives - now) / 1e3;

    o.delay += delay;
    o.delay_square += delay * delay;
    o.least = delay < o.least ? delay : o.least;
    o.most = delay > o.most ? delay : o.most;
    arrivals[i] = t.arrives;
    o.last = t.arrives > o.last ? t.arrives : o.last;
  }

  /* Whoever arrives after something that was sent later was overtaken */
  uint64_t soonest = UINT64_MAX;

  for (uint32_t i = messages; i-- > 0u;) {
    o.overtaken += arrivals[i] > soonest;
    soonest = arrivals[i] > 0u && arrivals[i] < soonest ? arrivals[i] : soonest;
  }

  lab_free(arrivals);

  uint32_t came = o.sent - o.lost;

  o.delay = came > 0u ? o.delay / came : 0.0;
  o.delay_square = came > 0u ? sqrt(fmax(0.0, o.delay_square / came - o.delay * o.delay)) : 0.0;

  return o;
}

/* Four standard deviations of a share of n */
static double four_sigma(double p, double n) { return 4.0 * sqrt(p * (1.0 - p) / n); }

static void model_delay(void) {
  lab_link link = { .latency = 80u * LAB_MS, .mtu = 1500u };
  outcome o = send_flow(&link, 10000u, 100u, 1000u, 1, FLOWS_ONE, 1u);

  row("latency 80 ms: mean", 80.0, o.delay, 0.0, "ms");
  row("latency 80 ms: spread", 0.0, o.delay_square, 1e-3, "ms");

  link.jitter = 30u * LAB_MS;
  o = send_flow(&link, 100000u, 100u, 1000u, 0, FLOWS_ONE, 2u);
  row("jitter 30 ms over 80 ms: mean", 95.0, o.delay, 0.15, "ms");
  row("jitter 30 ms over 80 ms: standard deviation", 30.0 / sqrt(12.0), o.delay_square, 0.1, "ms");
  row("jitter 30 ms over 80 ms: least", 80.0, o.least, 0.05, "ms");
  row("jitter 30 ms over 80 ms: most", 110.0, o.most, 0.05, "ms");
}

static void model_rate(void) {
  /* 1000 messages of ten full packets, each with a head of 40 bytes */
  lab_link link = { .bandwidth = 1000000u, .latency = 20u * LAB_MS, .mtu = 1500u };
  outcome o = send_flow(&link, 1000u, 15000u, 0u, 1, FLOWS_ONE, 1u);
  double seconds = (double)(o.last - LAB_SECOND) / 1e6 - 0.02;

  row("bandwidth 1 MB/s: bytes on the wire each second", 1e6, (double)o.counts.bytes_sent / seconds, 100.0, "bytes/s");
  row("bandwidth 1 MB/s: time of 15 MB", 15.4, seconds, 0.001, "s");

  /* Twice what the line carries, with room for 100,000 bytes: half goes through, and nobody waits longer than the room lasts */
  link = (lab_link){ .bandwidth = 1000000u, .queue = 100000u, .queue_drops = 1, .mtu = 1500u };
  o = send_flow(&link, 100000u, 960u, 500u, 0, FLOWS_ONE, 1u);
  row("offered twice the bandwidth: share lost", 0.5, (double)o.lost / o.sent, 0.005, "share");
  row("offered twice the bandwidth: longest wait", 100.0, o.most, 1.5, "ms");
}

static void model_loss(void) {
  static const double SHARES[] = { 0.001, 0.01, 0.1 };

  for (uint32_t i = 0u; i < LAB_COUNT(SHARES); ++i) {
    lab_link link = { .latency = 10u * LAB_MS, .loss = SHARES[i], .mtu = 1500u };
    char what[80];
    outcome o = send_flow(&link, 400000u, 500u, 1000u, 0, FLOWS_ONE, 5u + i);

    (void)lab_format(what, sizeof(what), "loss %.3f: share of datagrams lost", SHARES[i]);
    row(what, SHARES[i], (double)o.lost / o.sent, four_sigma(SHARES[i], o.sent), "share");

    /* A reliable line sends each packet until it arrives: p / (1 - p) more of them */
    o = send_flow(&link, 40000u, 15000u, 100000u, 1, FLOWS_ONE, 5u + i);
    (void)lab_format(what, sizeof(what), "loss %.3f: packets sent again for each one", SHARES[i]);
    row(what, SHARES[i] / (1.0 - SHARES[i]), (double)o.counts.packets_resent / 400000.0, 1.2 * four_sigma(SHARES[i], 400000.0), "share");
  }

  /* The same for one long message as for many short ones */
  static const uint64_t PACKETS[] = { 4096u, 6000u, 8000u, 20000u };

  for (uint32_t i = 0u; i < LAB_COUNT(PACKETS); ++i) {
    lab_link link = { .latency = 10u * LAB_MS, .loss = 0.1, .mtu = 1500u };
    char what[80];
    outcome o = send_flow(&link, 200u, PACKETS[i] * 1500u, LAB_SECOND, 1, FLOWS_ONE, 9u);

    (void)lab_format(what, sizeof(what), "loss 0.1 in messages of %u packets: sent again", (unsigned)PACKETS[i]);
    row(what, 0.1 / 0.9, (double)o.counts.packets_resent / (200.0 * (double)PACKETS[i]), 0.004, "share");
  }

  lab_link every = { .drop_every = 10u, .mtu = 1500u };

  row("every tenth packet, one line", 0.1, (double)send_flow(&every, 10000u, 500u, 1000u, 0, FLOWS_ONE, 1u).lost / 10000.0, 0.0, "share");
}

static void model_bursts(void) {
  static const struct { double share; uint32_t length; } CASES[] = { { 0.02, 8u }, { 0.05, 10u }, { 0.3, 4u }, { 0.6, 4u }, { 0.9, 10u } };

  for (uint32_t i = 0u; i < LAB_COUNT(CASES); ++i) {
    lab_link link = { .burst_loss = CASES[i].share, .burst_length = CASES[i].length, .mtu = 1500u };
    char what[80];
    outcome o = send_flow(&link, 1000000u, 500u, 1000u, 0, FLOWS_ONE, 21u + i);
    double p = CASES[i].share;

    /* Runs of equal length make neighbours alike, which widens the spread of the mean */
    double wide = sqrt(2.0 * CASES[i].length + 1.0);

    (void)lab_format(what, sizeof(what), "bursts of %u, share %.2f: packets lost on one line", CASES[i].length, p);
    row(what, p, (double)o.lost / o.sent, wide * four_sigma(p, o.sent), "share");
    (void)lab_format(what, sizeof(what), "bursts of %u, share %.2f: lost on a line of its own each", CASES[i].length, p);
    o = send_flow(&link, 400000u, 500u, 1000u, 0, FLOWS_NEW, 31u + i);
    row(what, p, (double)o.lost / o.sent, four_sigma(p, o.sent), "share");
  }

  lab_link link = { .burst_loss = 0.05, .burst_length = 10u, .mtu = 1500u };
  outcome o = send_flow(&link, 1000000u, 500u, 1000u, 0, FLOWS_ONE, 41u);

  row("bursts of 10: mean length", 10.0, (double)o.burst_packets / (o.bursts > 0u ? o.bursts : 1u), 0.7, "packets");
}

static void model_order(void) {
  lab_link link = { .latency = 20u * LAB_MS, .reorder = 0.05, .duplicate = 0.03, .mtu = 1500u };
  outcome o = send_flow(&link, 200000u, 500u, 1000u, 0, FLOWS_ONE, 3u);

  row("reorder 0.05: share marked", 0.05, (double)o.late / o.sent, four_sigma(0.05, o.sent), "share");
  row("reorder 0.05: share that others overtook", 0.05, (double)o.overtaken / o.sent, four_sigma(0.05, o.sent) + 0.0002, "share");
  row("duplicate 0.03: share", 0.03, (double)o.twice / o.sent, four_sigma(0.03, o.sent), "share");
}

/* Whole worlds */

#define HEAD(more) "{\"schema\":1,\"id\":\"c\",\"title\":\"c\",\"category\":\"network\",\"mode\":\"logical\"," more "}"

typedef struct {
  lab_scenario *scenario;
  lab_trace *trace;
  world *w;
  int ending;
} history;

static history live(const char *text) {
  char reason[160] = "";
  char why[256] = "";
  history h = { NULL, NULL, NULL, 0 };
  json *document = json_read(text, strlen(text), reason);

  h.scenario = document != NULL ? scenario_from(document, why) : NULL;

  if (h.scenario == NULL) {
    lab_die("calibration: %s%s", reason, why);
  }

  h.trace = trace_new(NULL, 0u, "calibration");
  h.w = world_new(h.scenario, h.trace);
  h.ending = world_run(h.w);

  return h;
}

static void bury(history *h) {
  char digest[65];

  trace_end(h->trace, digest);
  world_free(h->w);
  scenario_free(h->scenario);
}

static double last_done(const history *h) {
  uint64_t last = 0u;

  for (uint32_t i = 0u; i < h->w->node_count; ++i) {
    last = h->w->nodes[i].wants && h->w->nodes[i].done_at > last ? h->w->nodes[i].done_at : last;
  }

  return (double)last / 1e3;
}

static void world_times(void) {
  /* Connecting, greeting and the map take three round trips, and 64 blocks in windows of 16 four more */
  history h = live(HEAD("\"object\":{\"size\":65536,\"blockSize\":1024},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"consumer\"]}],"
                        "\"links\":[{\"with\":{\"latencyMs\":50}}],\"limits\":{\"window\":16}"));

  row("transfer of 64 blocks, window 16, 50 ms one way", 700.0, last_done(&h), 0.0, "ms");
  bury(&h);

  h = live(HEAD("\"object\":{\"size\":65536,\"blockSize\":1024},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"consumer\"]}],"
                "\"links\":[{\"from\":\"a\",\"to\":\"b\",\"oneWay\":true,\"with\":{\"latencyMs\":90}},{\"from\":\"b\",\"to\":\"a\",\"oneWay\":true,\"with\":{\"latencyMs\":10}}],"
                "\"limits\":{\"window\":16}"));
  row("the same with 10 ms there and 90 ms back", 700.0, last_done(&h), 0.0, "ms");
  bury(&h);

  /* A receiver that reads 1 MB/s needs 4 s for 4 MB, from however many it comes */
  h = live(HEAD("\"object\":{\"size\":4000000,\"blockSize\":10000},\"participants\":[{\"group\":\"near\",\"roles\":[\"producer\"]},{\"group\":\"far\",\"roles\":[\"producer\"]},"
                "{\"group\":\"b\",\"roles\":[\"consumer\"],\"download\":1000000}],\"topology\":{\"kind\":\"mesh\"},"
                "\"links\":[{\"from\":\"near\",\"to\":\"b\",\"with\":{\"latencyMs\":1}},{\"from\":\"far\",\"to\":\"b\",\"with\":{\"latencyMs\":1000}}]"));
  row("4 MB at 1 MB/s from one at 1 ms and one at 1000 ms", 4000.0, last_done(&h), 160.0, "ms");
  bury(&h);
}

static void world_partitions(void) {
  /* A partition from the first moment: no byte is received */
  history h = live(HEAD("\"object\":{\"size\":65536,\"blockSize\":1024},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"consumer\"]}],"
                        "\"timeoutMs\":30000,\"faults\":[{\"action\":\"partition\",\"sides\":[[\"a\"],[\"b\"]],\"atMs\":0}]"));

  row("partition from the start: participants that finished", 0.0, (double)h.w->counts.completions, 0.0, "participants");
  row("partition from the start: bytes received", 0.0, (double)h.w->line_counts.bytes_received, 0.0, "bytes");
  bury(&h);

  /* b is cut off for 20 s, and c for 2 s within them */
  h = live(HEAD("\"object\":{\"size\":65536,\"blockSize\":1024},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"consumer\"]},"
                "{\"group\":\"c\",\"roles\":[\"consumer\"]}],\"faults\":[{\"action\":\"partition\",\"sides\":[[\"a\",\"c\"],[\"b\"]],\"atMs\":0,\"forMs\":20000},"
                "{\"action\":\"partition\",\"sides\":[[\"a\",\"b\"],[\"c\"]],\"atMs\":1000,\"forMs\":2000}]"));
  row("two partitions at once: b finished before its own ended", 0.0, (double)(h.w->nodes[1].done_at != 0u && h.w->nodes[1].done_at < 20u * LAB_SECOND), 0.0, "yes or no");
  bury(&h);

  /* One of ten stops for 30 s, another for 1 s */
  h = live(HEAD("\"object\":{\"size\":65536,\"blockSize\":1024},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"]},{\"group\":\"b\",\"roles\":[\"consumer\"],\"count\":10,\"startMs\":60000}],"
                "\"faults\":[{\"action\":\"stop\",\"group\":\"a\",\"atMs\":10,\"forMs\":90000},{\"action\":\"stop\",\"group\":\"a\",\"atMs\":20,\"forMs\":1000}]"));
  row("a longer stop outlives a shorter one: finished before its end", 0.0, (double)(h.w->nodes[1].done_at != 0u && h.w->nodes[1].done_at < 90u * LAB_SECOND), 0.0, "yes or no");
  bury(&h);
}

static void world_shares(void) {
  /* Four that upload through one line of 1 MB/s: 4 MB leave in 4 s, whoever asks */
  history h = live(HEAD("\"object\":{\"size\":1000000,\"blockSize\":10000},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"],\"upload\":1000000},"
                        "{\"group\":\"b\",\"roles\":[\"consumer\"],\"count\":4}],\"topology\":{\"kind\":\"star\"}"));

  row("four readers of one who sends 1 MB/s: time of 4 MB", 4000.0, last_done(&h), 160.0, "ms");
  bury(&h);

  /* The relay's line is shared in the same way. Loss of nothing: each byte that is received was sent once on each half. */
  h = live(HEAD("\"object\":{\"size\":1000000,\"blockSize\":10000},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"],\"hidden\":true},"
                "{\"group\":\"b\",\"roles\":[\"consumer\"],\"count\":2},{\"group\":\"r\",\"roles\":[\"relay\"],\"relay\":{\"bandwidth\":1000000}}],\"topology\":{\"kind\":\"relay\"}"));
  row("two readers through a relay of 1 MB/s: time of 2 MB", 2000.0, last_done(&h), 120.0, "ms");
  bury(&h);

  /* Copies on the second half of a relayed way */
  h = live(HEAD("\"timeoutMs\":60000,\"object\":{\"size\":1000000,\"blockSize\":10000},\"participants\":[{\"group\":\"a\",\"roles\":[\"producer\"],\"hidden\":true},"
                "{\"group\":\"b\",\"roles\":[\"consumer\"]},{\"group\":\"r\",\"roles\":[\"relay\"]}],\"topology\":{\"kind\":\"relay\"},"
                "\"links\":[{\"from\":\"r\",\"to\":\"b\",\"oneWay\":true,\"with\":{\"duplicate\":1}}]"));
  row("every message after a relay comes twice: refused", 1.0, h.w->counts.invalid_messages > 0u, 0.0, "yes or no");
  bury(&h);
}

/* Real sockets on this computer, with a proxy between them */

typedef struct {
  int listener;
  uint16_t port;
  uint64_t give;                 /* Sends this many bytes to whoever calls; 0 returns what it gets */
  atomic_int stop;
  pthread_t thread;
} server;

static void *serve(void *arg) {
  server *s = (server *)arg;
  static uint8_t data[16384];

  while (!atomic_load(&s->stop)) {
    int fd = net_accept(s->listener, lab_now_us() + 50u * LAB_MS);

    if (fd < 0) {
      continue;
    }

    for (uint64_t left = s->give; left > 0u;) {
      size_t some = left < sizeof(data) ? (size_t)left : sizeof(data);

      if (net_write(fd, data, some, lab_now_us() + 30u * LAB_SECOND) != 0) {
        break;
      }

      left -= some;
    }

    long n;

    while (s->give == 0u && (n = net_read_some(fd, data, sizeof(data), lab_now_us() + 20u * LAB_SECOND)) > 0 && net_write(fd, data, (size_t)n, lab_now_us() + LAB_SECOND) == 0) {
    }

    net_close(fd);
  }

  return NULL;
}

static void serve_begin(server *s, uint64_t give) {
  memset(s, 0, sizeof(*s));
  s->give = give;
  s->listener = net_listen(0u, &s->port);

  if (s->listener < 0 || platform_thread(&s->thread, serve, s) != 0) {
    lab_die("calibration: no server");
  }
}

static void serve_end(server *s) {
  atomic_store(&s->stop, 1);
  (void)pthread_join(s->thread, NULL);
  net_close(s->listener);
}

/* Milliseconds for a byte to go and return, one at a time */
static lab_summary echoes(uint16_t port, uint32_t count) {
  double *times = (double *)lab_alloc(count, sizeof(double));
  int fd = net_connect(port, lab_now_us() + LAB_SECOND);
  uint8_t byte = 1u;
  uint32_t got = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    uint64_t begun = lab_now_us();

    if (net_write(fd, &byte, 1u, begun + LAB_SECOND) != 0 || net_read(fd, &byte, 1u, begun + 20u * LAB_SECOND) != 0) {
      break;
    }

    times[got++] = (double)(lab_now_us() - begun) / 1e3;
  }

  net_close(fd);

  lab_summary s = summary_of(times, got);

  lab_free(times);

  return s;
}

static double seconds_to_read(uint16_t port, uint64_t bytes) {
  static uint8_t data[16384];
  uint64_t begun = lab_now_us();
  int fd = net_connect(port, begun + LAB_SECOND);
  uint64_t got = 0u;
  long n;

  while (got < bytes && (n = net_read_some(fd, data, sizeof(data), begun + 60u * LAB_SECOND)) > 0) {
    got += (uint64_t)n;
  }

  net_close(fd);

  return got == bytes ? (double)(lab_now_us() - begun) / 1e6 : NAN;
}

static void sockets_delay(void) {
  server s;
  lab_link none = { .mtu = 1500u };
  lab_link link = { .latency = 25u * LAB_MS, .mtu = 1500u };

  serve_begin(&s, 0u);

  double bare = echoes(s.port, 200u).median;
  lab_proxy *p = proxy_new(s.port, &none, &none, 1u);
  double through = echoes(proxy_port(p), 200u).median;

  row("sockets: a proxy without conditions adds", 0.0, through - bare, 1.0, "ms");
  proxy_free(p);

  p = proxy_new(s.port, &link, &link, 1u);
  row("sockets: latency 25 ms each way, round trip", 50.0, echoes(proxy_port(p), 40u).median, 4.0, "ms");
  proxy_free(p);

  link.jitter = 40u * LAB_MS;
  p = proxy_new(s.port, &link, &none, 1u);

  lab_summary shaken = echoes(proxy_port(p), 200u);

  row("sockets: jitter 40 ms one way over 25 ms: mean", 45.0, shaken.mean, 5.0, "ms");
  row("sockets: jitter 40 ms one way: standard deviation", 40.0 / sqrt(12.0), shaken.deviation, 2.0, "ms");
  proxy_free(p);

  /* A tenth of the packets is lost: that share of the echoes waits for the least time until a packet is sent again, more often where it is lost twice */
  link = (lab_link){ .latency = 5u * LAB_MS, .loss = 0.1, .mtu = 1500u };
  p = proxy_new(s.port, &link, &none, 1u);

  lab_summary lossy = echoes(proxy_port(p), 1000u);

  row("sockets: loss 0.1 one way: median", 5.0, lossy.median, 2.0, "ms");
  row("sockets: loss 0.1 one way: longest is longer than one repeat", 1.0, lossy.most > 14.0, 0.0, "yes or no");
  proxy_free(p);
  serve_end(&s);
}

static void sockets_rate(void) {
  server s;
  lab_link none = { .mtu = 1500u };
  lab_link link = { .bandwidth = 2000000u, .latency = 10u * LAB_MS, .mtu = 1500u };

  serve_begin(&s, 4000000u);

  lab_proxy *p = proxy_new(s.port, &none, &link, 1u);

  /* Forty bytes of every packet are its head */
  row("sockets: 4 MB at 2 MB/s", 2.0 * 1540.0 / 1500.0, seconds_to_read(proxy_port(p), 4000000u), 0.1, "s");

  line_counts counts;

  memset(&counts, 0, sizeof(counts));
  proxy_counts(p, &counts);
  row("sockets: bytes that the proxy says it carried", 4000000.0, (double)counts.bytes_received, 0.0, "bytes");
  proxy_free(p);
  serve_end(&s);
}

typedef struct {
  lab_proxy *proxy;
  uint64_t after;
  uint64_t healed;
} healing;

static void *heal_later(void *arg) {
  healing *h = (healing *)arg;

  lab_sleep_us(h->after);
  h->healed = lab_now_us();
  proxy_block(h->proxy, 0u);

  return NULL;
}

/* Milliseconds from the end of a partition to the byte that was sent during it, or NAN when none came */
static double wait_after_return(lab_proxy *p, int fd) {
  uint8_t byte = 1u;
  pthread_t thread;
  healing h = { p, 100u * LAB_MS, 0u };

  proxy_block(p, 3u);
  lab_sleep_us(50u * LAB_MS);

  uint64_t begun = lab_now_us();

  (void)net_write(fd, &byte, 1u, begun + LAB_SECOND);

  if (platform_thread(&thread, heal_later, &h) != 0) {
    lab_die("calibration: no thread");
  }

  int back = net_read(fd, &byte, 1u, begun + 5u * LAB_SECOND) == 0;
  uint64_t came = lab_now_us();

  (void)pthread_join(thread, NULL);

  return back ? ((double)came - (double)h.healed) / 1e3 : NAN;
}

static void sockets_partition(void) {
  enum { TIMES = 11 };

  server s;
  lab_link none = { .mtu = 1500u };
  uint8_t byte = 1u;
  double waits[TIMES];
  uint32_t came = 0u;

  serve_begin(&s, 0u);

  lab_proxy *p = proxy_new(s.port, &none, &none, 1u);
  int fd = net_connect(proxy_port(p), lab_now_us() + LAB_SECOND);

  row("sockets: an echo before the partition", 1.0, net_write(fd, &byte, 1u, lab_now_us() + LAB_SECOND) == 0 && net_read(fd, &byte, 1u, lab_now_us() + LAB_SECOND) == 0, 0.0, "yes or no");
  proxy_block(p, 3u);
  lab_sleep_us(50u * LAB_MS);

  uint64_t begun = lab_now_us();

  (void)net_write(fd, &byte, 1u, begun + LAB_SECOND);
  row("sockets: anything during it", 0.0, net_read(fd, &byte, 1u, begun + 300u * LAB_MS) == 0, 0.0, "yes or no");
  proxy_block(p, 0u);
  (void)net_read(fd, &byte, 1u, lab_now_us() + 5u * LAB_SECOND);

  for (uint32_t i = 0u; i < TIMES; ++i) {
    double wait = wait_after_return(p, fd);

    if (!isnan(wait)) {
      waits[came++] = wait;
    }
  }

  row("sockets: partitions after which what waited came", (double)TIMES, (double)came, 0.0, "partitions");
  row("sockets: from the return to what waited, median", 0.0, came > 0u ? summary_of(waits, came).median : NAN, 60.0, "ms");
  net_close(fd);
  proxy_free(p);
  serve_end(&s);
}

/* How late this computer ends a wait of the kind that a proxy makes, and a sleep, taken while the sockets are measured */
typedef struct {
  pthread_t thread;
  atomic_int stop;
  double waits[2048];
  double sleeps[2048];
  uint32_t count;
} sleeper;

static void *sleep_and_note(void *arg) {
  enum { REST = 5 };

  sleeper *s = (sleeper *)arg;

  while (!atomic_load(&s->stop)) {
    uint64_t begun = lab_now_us();

    (void)poll(NULL, 0u, REST);

    uint64_t between = lab_now_us();

    lab_sleep_us(REST * LAB_MS);
    s->waits[s->count % 2048u] = (double)(between - begun) / 1e3 - REST;
    s->sleeps[s->count++ % 2048u] = (double)(lab_now_us() - between) / 1e3 - REST;
  }

  return NULL;
}

static void beside_a_sleeper(const char *name, void (*run)(void)) {
  static sleeper s;

  s.count = 0u;
  atomic_store(&s.stop, 0);

  if (platform_thread(&s.thread, sleep_and_note, &s) != 0) {
    lab_die("calibration: no thread");
  }

  run();
  atomic_store(&s.stop, 1);
  (void)pthread_join(s.thread, NULL);

  uint32_t count = s.count < 2048u ? s.count : 2048u;
  lab_summary waits = summary_of(s.waits, count);
  lab_summary sleeps = summary_of(s.sleeps, count);

  printf("       %s: this computer ended a wait of 5 ms late by %.2f ms (median), %.2f ms (95 of 100), %.2f ms (most)\n", name, waits.median, waits.p95, waits.most);
  printf("       %s: and a sleep of 5 ms by %.2f ms (median), %.2f ms (95 of 100), %.2f ms (most)\n", name, sleeps.median, sleeps.p95, sleeps.most);
}

static const struct { const char *name; void (*run)(void); } PARTS[] = {
  { "delay", model_delay }, { "rate", model_rate }, { "loss", model_loss }, { "bursts", model_bursts }, { "order", model_order }, { "times", world_times },
  { "partitions", world_partitions }, { "shares", world_shares }, { "sockets-delay", sockets_delay }, { "sockets-rate", sockets_rate }, { "sockets-partition", sockets_partition }
};

int main(int argc, char **argv) {
  printf("       %-58s %14s %14s %10s  %s\n", "condition", "defined", "measured", "slack", "unit");

  for (uint32_t i = 0u; i < LAB_COUNT(PARTS); ++i) {
    if (argc < 2 || strcmp(argv[1], PARTS[i].name) == 0) {
      if (strncmp(PARTS[i].name, "sockets", 7u) == 0) {
        beside_a_sleeper(PARTS[i].name, PARTS[i].run);
      } else {
        PARTS[i].run();
      }
    }
  }

  printf("%u conditions, %u not as defined\n", g_rows, g_failed);

  return g_failed == 0u ? 0 : 1;
}
