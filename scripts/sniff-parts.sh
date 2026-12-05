#!/bin/sh
cd /mnt/g/tvdump || exit 1
IMG=mmcblk0.img
tail -n +2 parts.csv | while IFS=, read name start sectors; do
  name=$(echo $name | tr -d '"')
  start=$(echo $start | tr -d '"')
  off=$((start*512))
  dd if=$IMG bs=512 skip=$start count=64 of=/tmp/p.bin status=none
  ft=$(file -b /tmp/p.bin | cut -c1-70)
  echo "$name @$((off/1024/1024))MB : $ft"
done | sort -t@ -k2 -n
