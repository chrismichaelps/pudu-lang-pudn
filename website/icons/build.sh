#!/usr/bin/env bash
# Draws every picture that is not an SVG from the ones Lockup.pudu writes: the icons browsers ask
# for, the files the brand page offers, the link preview, the banner, and the desktop app's icon.
# The results are committed, so a build of the site does not need these tools.
#
#   Needs rsvg-convert, magick, and Chrome. CHROME names another browser of its family.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."

CHROME="${CHROME:-/Applications/Google Chrome.app/Contents/MacOS/Google Chrome}"
OUT="template/public"
APP="../packages/desktop/assets"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

pudu run Lockup.pudu

draw() { rsvg-convert -w "$2" "$1" -o "$3"; }

for size in 16 32 48; do draw icons/icon.svg "${size}" "${WORK}/${size}.png"; done
magick "${WORK}/16.png" "${WORK}/32.png" "${WORK}/48.png" icons/favicon.ico
draw icons/icon.svg 180 icons/apple-touch-icon.png
draw icons/icon.svg 192 icons/icon-192.png
draw icons/icon.svg 512 icons/icon-512.png
draw "${OUT}/avatar.svg" 1000 "${OUT}/avatar.png"
draw "${OUT}/mark.svg" 1000 "${OUT}/mark.png"
draw "${OUT}/app-icon.svg" 1024 "${OUT}/app-icon.png"
magick icons/field.ppm -strip -define png:compression-level=9 "PNG8:${OUT}/field.png"
cp "${OUT}/app-icon.png" "${APP}/icon.png"

shoot() {
  "${CHROME}" --headless=new --hide-scrollbars --allow-file-access-from-files \
    --window-size="$1" --force-device-scale-factor="$3" --screenshot="${PWD}/$2" "file://${PWD}/icons/cover.html" 2>/dev/null
}
shoot 1200,630 "${OUT}/cover.png" 1
shoot 1500,500 "${OUT}/banner.png" 2
for picture in cover banner; do magick "${OUT}/${picture}.png" -strip -colors 64 -define png:compression-level=9 "PNG8:${OUT}/${picture}.png"; done
