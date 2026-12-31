/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>
#include "pudn_internal.h"

#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#define PUDN_EDGE_MAX_RAM_BYTES (1024ULL * 1024ULL * 1024ULL)       /* 1 GiB */
#define PUDN_HIGH_MIN_RAM_BYTES (8ULL * 1024ULL * 1024ULL * 1024ULL) /* 8 GiB */
#define PUDN_FALLBACK_RAM_BYTES (512ULL * 1024ULL * 1024ULL)        /* 512 MiB */
#define PUDN_MAX_REPORTED_CORES 1024

/*
 * NAME
 *      pudn_accel_hw_cpu_cores - query online logical CPU core count
 *
 * SYNOPSIS
 *      int32_t pudn_accel_hw_cpu_cores(void);
 *
 * DESCRIPTION
 *      Calls sysconf(_SC_NPROCESSORS_ONLN) and clamps the result to
 *      [1, 1024] so restricted containers never report zero or negative cores.
 *
 * RETURN VALUE
 *      Returns an integer core count in [1, 1024].
 */
int32_t pudn_accel_hw_cpu_cores(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN); /* Online logical processors */

  if (n < 1) {
    return 1;
  }

  if (n > PUDN_MAX_REPORTED_CORES) {
    return PUDN_MAX_REPORTED_CORES;
  }

  return (int32_t)n;
}

/*
 * NAME
 *      pudn_accel_hw_ram_bytes - query total physical host memory in bytes
 *
 * SYNOPSIS
 *      uint64_t pudn_accel_hw_ram_bytes(void);
 *
 * DESCRIPTION
 *      Reads hw.memsize via sysctlbyname() on macOS or _SC_PHYS_PAGES *
 *      _SC_PAGE_SIZE on POSIX systems. Falls back to 512 MiB if unavailable.
 *
 * RETURN VALUE
 *      Returns physical RAM size in bytes.
 */
uint64_t pudn_accel_hw_ram_bytes(void) {
#if defined(__APPLE__)
  uint64_t mem = 0;
  size_t len = sizeof(mem);

  if (sysctlbyname("hw.memsize", &mem, &len, NULL, 0) == 0 && mem > 0) {
    return mem;
  }
#endif
  long pages = sysconf(_SC_PHYS_PAGES);
  long page_size = sysconf(_SC_PAGE_SIZE);

  if (pages > 0 && page_size > 0) {
    return (uint64_t)pages * (uint64_t)page_size;
  }

  return PUDN_FALLBACK_RAM_BYTES; /* Conservative edge fallback */
}

/*
 * NAME
 *      pudn_accel_hw_flags - report compiled SIMD and crypto ISA flags
 *
 * SYNOPSIS
 *      int32_t pudn_accel_hw_flags(void);
 *
 * DESCRIPTION
 *      Encodes active hardware feature macros (NEON, ARMv8 Crypto, AVX2,
 *      Apple Silicon unified memory) into a bitmask of PUDN_HW_FLAG_* bits.
 *
 * RETURN VALUE
 *      Returns the feature bitmask.
 */
int32_t pudn_accel_hw_flags(void) {
  int32_t flags = 0;
#if defined(__ARM_NEON) && defined(__aarch64__)
  flags |= PUDN_HW_FLAG_NEON;
#endif
#if defined(__ARM_FEATURE_CRYPTO) && defined(__aarch64__)
  flags |= PUDN_HW_FLAG_ARM_CRYPTO;
#endif
#if defined(__AVX2__)
  flags |= PUDN_HW_FLAG_AVX2;
#endif
#if defined(__APPLE__) && defined(__aarch64__)
  flags |= PUDN_HW_FLAG_UNIFIED_MEM;
#endif
  return flags;
}

/*
 * NAME
 *      pudn_accel_hw_recommended_tier - classify host into an operating tier
 *
 * SYNOPSIS
 *      int32_t pudn_accel_hw_recommended_tier(void);
 *
 * DESCRIPTION
 *      Combines core count, physical RAM, and SIMD flags to select:
 *      0 (ConstrainedEdge: <= 2 cores or <= 1 GiB RAM),
 *      2 (HighThroughput: >= 8 cores, >= 8 GiB RAM, and NEON or AVX2),
 *      or 1 (StandardNode) otherwise.
 *
 * RETURN VALUE
 *      Returns 0, 1, or 2.
 */
int32_t pudn_accel_hw_recommended_tier(void) {
  int32_t cores = pudn_accel_hw_cpu_cores();
  uint64_t ram = pudn_accel_hw_ram_bytes();
  int32_t flags = pudn_accel_hw_flags();

  if (cores <= 2 || ram <= PUDN_EDGE_MAX_RAM_BYTES) {
    return 0; /* ConstrainedEdge */
  }

  if (cores >= 8 && ram >= PUDN_HIGH_MIN_RAM_BYTES
      && (flags & (PUDN_HW_FLAG_NEON | PUDN_HW_FLAG_AVX2)) != 0) {
    return 2; /* HighThroughput */
  }

  return 1;   /* StandardNode */
}
