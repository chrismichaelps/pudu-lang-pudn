#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Packs the extension for a store or for another person. ICONS=1 also draws its icons again from
# the brand mark, which needs rsvg-convert and magick. A browser can load the extension folder as it is.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"
MARK="../../website/template/public/mark.svg"

if [[ -n "${ICONS:-}" ]]; then
  square() { magick -background none - -gravity center -extent "$1x$1" -strip "extension/icons/$2-$1.png"; }
  for size in 16 32 48 128; do
    rsvg-convert -h "${size}" "${MARK}" | square "${size}" on
    sed 's/#E3271B/#8A8280/g' "${MARK}" | rsvg-convert -h "${size}" | square "${size}" off
  done
fi

mkdir -p dist
rm -f dist/pudn-devtools.zip
(cd extension && zip -qrX ../dist/pudn-devtools.zip . -x '.*')
echo "Built dist/pudn-devtools.zip"
