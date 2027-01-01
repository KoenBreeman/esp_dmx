#!/bin/sh
set -eu
cd /config/r148-4cc4e8992a
sha256sum -c SHA256SUMS.txt
out=evidence/synology/$(date -u +%Y%m%dT%H%M%SZ)
mkdir -p evidence/synology
mkdir "$out"
esphome version > "$out/version.log" 2>&1
for action in config compile; do
  for profile in s3-gateway s3-on atom-on atom-off s3-off; do
    log="$out/$action-$profile.log"
    if ! esphome "$action" "dmx-r148-4cc4e8992a-$profile.yaml" > "$log" 2>&1; then
      tail -60 "$log"
      exit 1
    fi
    tail -1 "$log"
  done
done
cd "$out"
sha256sum *.log > SHA256SUMS.txt
sha256sum -c SHA256SUMS.txt
