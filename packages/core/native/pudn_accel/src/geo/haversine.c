/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <math.h>
#include "pudn_internal.h"

#define EARTH_MEAN_RADIUS_M 6371008.8
#define DEG_TO_RAD 0.017453292519943295769
#define MAX_LAT_E6 90000000
#define MAX_LON_E6 180000000

/*
 * NAME
 *      pudn_accel_geo_distance_m - compute WGS-84 great-circle distance in meters
 *
 * SYNOPSIS
 *      int32_t pudn_accel_geo_distance_m(int32_t lat1_e6, int32_t lon1_e6,
 *                                        int32_t lat2_e6, int32_t lon2_e6);
 *
 * DESCRIPTION
 *      Evaluates the Haversine formula on the IUGG mean Earth radius
 *      (6,371,008.8 m) for micro-degree coordinates (degrees * 1_000_000),
 *      clamping intermediate values to [0.0, 1.0] to prevent NaN at antipodes.
 *
 * RETURN VALUE
 *      Returns rounded distance in meters in [0, 20015115], or
 *      PUDN_RC_INVALID_ARG if any coordinate lies outside WGS-84 bounds.
 */
int32_t pudn_accel_geo_distance_m(int32_t lat1_e6, int32_t lon1_e6, int32_t lat2_e6, int32_t lon2_e6) {
  if (lat1_e6 < -MAX_LAT_E6 || lat1_e6 > MAX_LAT_E6
      || lat2_e6 < -MAX_LAT_E6 || lat2_e6 > MAX_LAT_E6
      || lon1_e6 < -MAX_LON_E6 || lon1_e6 > MAX_LON_E6
      || lon2_e6 < -MAX_LON_E6 || lon2_e6 > MAX_LON_E6) {
    return PUDN_RC_INVALID_ARG;
  }

  double lat1 = ((double)lat1_e6 * 1e-6) * DEG_TO_RAD;
  double lon1 = ((double)lon1_e6 * 1e-6) * DEG_TO_RAD;
  double lat2 = ((double)lat2_e6 * 1e-6) * DEG_TO_RAD;
  double lon2 = ((double)lon2_e6 * 1e-6) * DEG_TO_RAD;

  double dlat = lat2 - lat1;
  double dlon = lon2 - lon1;

  double s_lat = sin(dlat * 0.5);
  double s_lon = sin(dlon * 0.5);
  double a = s_lat * s_lat + cos(lat1) * cos(lat2) * s_lon * s_lon;

  if (a < 0.0) {
    a = 0.0;
  }

  if (a > 1.0) {
    a = 1.0;
  }

  double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
  double meters = EARTH_MEAN_RADIUS_M * c;

  return (int32_t)(meters + 0.5);
}

/*
 * NAME
 *      pudn_accel_geo_quantize_e6 - snap coordinate to coarse privacy grid center
 *
 * SYNOPSIS
 *      int32_t pudn_accel_geo_quantize_e6(int32_t coord_e6, int32_t grid_e6);
 *
 * DESCRIPTION
 *      Quantizes a micro-degree coordinate onto the midpoint of a grid_e6-wide
 *      cell using 64-bit Euclidean floor division so negative hemispheres
 *      quantize symmetrically without exposing exact GPS locations.
 *
 * RETURN VALUE
 *      Returns the quantized micro-degree coordinate, or PUDN_RC_INVALID_ARG
 *      when grid_e6 <= 0 or coord_e6 is outside [-180000000, +180000000].
 */
int32_t pudn_accel_geo_quantize_e6(int32_t coord_e6, int32_t grid_e6) {
  if (grid_e6 <= 0 || coord_e6 < -MAX_LON_E6 || coord_e6 > MAX_LON_E6) {
    return PUDN_RC_INVALID_ARG;
  }

  int64_t c = (int64_t)coord_e6;
  int64_t g = (int64_t)grid_e6;

  /* Euclidean floor division keeps negative hemispheres symmetric */
  int64_t cell = (c >= 0) ? (c / g) : ((c - g + 1) / g);
  int64_t center = cell * g + (g / 2); /* Grid cell midpoint */

  if (center > MAX_LON_E6) {
    center = MAX_LON_E6;
  }

  if (center < -MAX_LON_E6) {
    center = -MAX_LON_E6;
  }

  return (int32_t)center;
}
