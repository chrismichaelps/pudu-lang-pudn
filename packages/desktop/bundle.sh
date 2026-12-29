#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Builds PUDN.app and a disk image that carry their own engine, on macOS.
# Set SIGN_IDENTITY to a Developer ID to sign for other computers; without one
# the app is signed for this computer only.
set -euo pipefail

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENGINE_DIR="$(cd "${APP_DIR}/../sdk/native/pudn_sdk" && pwd)"
OUT="${APP_DIR}/dist/macos"
APP="${OUT}/PUDN.app"
IDENTITY="${SIGN_IDENTITY:--}"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "bundle.sh makes the macOS app; see README.md for running PUDN on Linux" >&2
  exit 2
fi

bash "${ENGINE_DIR}/build.sh"
cd "${APP_DIR}"
pudu install
pudu desktop bundle

# The engine goes where the app looks for it first
mkdir -p "${APP}/Contents/Frameworks"
install -m 0755 "${ENGINE_DIR}/libpudn_sdk.dylib" "${APP}/Contents/Frameworks/"

# Without this library the system could not hand the app a file to open
"${CC:-clang}" -std=c11 -O2 -Wall -Wextra -Werror -dynamiclib -mmacosx-version-min=12.0 \
  -install_name @rpath/libpudn_open.dylib -framework ApplicationServices \
  "${APP_DIR}/native/pudn_open/open_files.c" -o "${APP}/Contents/Frameworks/libpudn_open.dylib"

chmod 0755 "${APP}/Contents/MacOS/pudn"

# What a .pudn file looks like in folders, at each size the system draws
ICONS="$(mktemp -d)/document.iconset"
mkdir "${ICONS}"
for size in 16 32 128 256 512; do
  sips -s format png -z "${size}" "${size}" "${APP_DIR}/assets/document.png" --out "${ICONS}/icon_${size}x${size}.png" >/dev/null
  sips -s format png -z "$((size * 2))" "$((size * 2))" "${APP_DIR}/assets/document.png" --out "${ICONS}/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "${ICONS}" -o "${APP}/Contents/Resources/document.icns"

# The page plays media from this machine's own address
PLIST="${APP}/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Add :NSAppTransportSecurity dict" -c "Add :NSAppTransportSecurity:NSAllowsLocalNetworking bool true" "${PLIST}"
/usr/libexec/PlistBuddy -c "Add :NSLocalNetworkUsageDescription string PUDN finds people on your network who have the same files." "${PLIST}"

# The type of .pudn files, which this app defines and opens
/usr/libexec/PlistBuddy -c "Merge ${APP_DIR}/macos/file-type.plist" "${PLIST}"

SIGN=(codesign --force --sign "${IDENTITY}")
if [[ "${IDENTITY}" != "-" ]]; then SIGN+=(--options runtime --timestamp); fi
"${SIGN[@]}" "${APP}/Contents/Frameworks/libpudn_sdk.dylib" "${APP}/Contents/Frameworks/libpudn_open.dylib"
"${SIGN[@]}" "${APP}"
codesign --verify --deep --strict "${APP}"

VERSION="$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "${PLIST}")"
STAGE="$(mktemp -d)"
ditto "${APP}" "${STAGE}/PUDN.app"
ln -s /Applications "${STAGE}/Applications"
hdiutil create -quiet -ov -volname PUDN -srcfolder "${STAGE}" -format UDZO "${OUT}/PUDN-${VERSION}.dmg"
echo "Built ${APP} and ${OUT}/PUDN-${VERSION}.dmg"
