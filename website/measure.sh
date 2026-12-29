#!/usr/bin/env bash
# Measures what serving pages as objects saves: the mean size of a published page and of its pack,
# both compressed with Brotli at level 5. Run it after build.sh. It needs brotli.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/_site"

pages=0 raw=0 whole=0 packed=0
while IFS= read -r pack; do
  page="${pack#pages/}"
  page="${page%.pack}.html"
  pages=$((pages + 1))
  raw=$((raw + $(wc -c < "${page}")))
  whole=$((whole + $(brotli -q 5 -c "${page}" | wc -c)))
  packed=$((packed + $(brotli -q 5 -c "${pack}" | wc -c)))
done < <(find pages -name '*.pack')

echo "${pages} pages: $((raw / pages)) bytes each, $((whole / pages)) compressed, $((packed / pages)) as a pack, $((100 - 100 * packed / whole)) percent less"
