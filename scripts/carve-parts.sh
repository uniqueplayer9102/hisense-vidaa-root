#!/bin/sh
cd /mnt/g/tvdump || exit 1
mkdir -p extract
IMG=mmcblk0.img
# name start sectors
for spec in "kernel_a 4096 16384" "kernel_b 81921 32768" "dtb 139265 2048" "rootfs_a 206081 73728" "rootfs_b 279809 73728"; do
  set -- $spec
  name=$1; start=$2; count=$3
  dd if=$IMG of=extract/$name.bin bs=512 skip=$start count=$count status=none
  echo "$name: $(stat -c %s extract/$name.bin) bytes, $(file -b extract/$name.bin | cut -c1-60)"
done
echo "--- dtb strings ---"
strings extract/dtb.bin | grep -iE "hisense|m7332|43a6|vidaa|model" | head -10
echo "--- tools ---"
for t in unsquashfs dtc binwalk; do command -v $t >/dev/null && echo "$t ok" || echo "$t missing"; done
