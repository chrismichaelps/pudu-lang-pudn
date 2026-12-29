#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Runs distance.py in a throwaway Linux container, from any system that has one.
#   bash packages/sdk/native/pudn_sdk/bench/distance.sh [options of distance.py]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../.." && pwd)"
IMAGE="$(printf 'FROM gcc:15\nRUN apt-get -qq update && apt-get -qq install -y iproute2\n' | docker build -q -)"
docker run --rm --privileged -v "${ROOT}:/source:ro" "${IMAGE}" bash -ec '
  cp -r /source/packages /packages
  CC=gcc bash /packages/sdk/native/pudn_sdk/build.sh >/dev/null
  exec python3 /packages/sdk/native/pudn_sdk/bench/distance.py /packages/sdk/native/pudn_sdk/pudn "$@"
' distance "$@"
