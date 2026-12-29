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

# The same sources give the same bytes, so anyone can compare a package with the code it came from.
python3 - <<'PACK'
import hashlib, pathlib, zipfile

root, out = pathlib.Path("extension"), pathlib.Path("dist/pudn-devtools.zip")
out.parent.mkdir(exist_ok=True)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as packed:
    for path in sorted(p for p in root.rglob("*") if p.is_file() and not p.name.startswith(".")):
        entry = zipfile.ZipInfo(path.relative_to(root).as_posix(), (1980, 1, 1, 0, 0, 0))
        entry.external_attr = 0o644 << 16
        entry.compress_type = zipfile.ZIP_DEFLATED
        packed.writestr(entry, path.read_bytes())
print(hashlib.sha256(out.read_bytes()).hexdigest(), out)
PACK
