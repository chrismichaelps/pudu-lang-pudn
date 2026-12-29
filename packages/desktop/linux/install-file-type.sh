#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
# Teaches a Linux desktop what a .pudn file is and how it looks, for this user only.
#   bash packages/desktop/linux/install-file-type.sh [--remove]
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DATA="${XDG_DATA_HOME:-${HOME}/.local/share}"
ICON="${DATA}/icons/hicolor/scalable/mimetypes/application-vnd.pudn+json.svg"
TYPE="${DATA}/mime/packages/pudn.xml"

if [[ "${1:-}" == "--remove" ]]; then
  rm -f "${ICON}" "${TYPE}"
else
  install -D -m 0644 "${HERE}/../assets/document.svg" "${ICON}"
  install -D -m 0644 "${HERE}/pudn.xml" "${TYPE}"
fi

mkdir -p "${DATA}/mime/packages"
update-mime-database "${DATA}/mime"
if command -v gtk-update-icon-cache >/dev/null; then gtk-update-icon-cache -q -t -f "${DATA}/icons/hicolor" || true; fi
