#!/bin/sh
# aarch64 attempt with the 32-bit VIDAA kernel + DTB.
Z=/mnt/g/tvdump/extract/zImage.bin
DTB=/mnt/g/tvdump/extract/dtb.bin

echo "===== aarch64 virt cortex-a53 + dtb (20s) ====="
timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a53 -m 1536 \
  -nographic -no-reboot -display none -audiodev none,id=a0 \
  -dtb "$DTB" -kernel "$Z" \
  -append "console=ttyAMA0 earlycon ignore_loglevel" > /tmp/a64_dtb.log 2>&1
echo "exit: $? size: $(wc -c < /tmp/a64_dtb.log)"
head -20 /tmp/a64_dtb.log

echo "===== aarch64 virt cortex-a53 no dtb (20s) ====="
timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a53 -m 1536 \
  -nographic -no-reboot -display none -audiodev none,id=a0 \
  -kernel "$Z" \
  -append "console=ttyAMA0 earlycon ignore_loglevel" > /tmp/a64_nodtb.log 2>&1
echo "exit: $? size: $(wc -c < /tmp/a64_nodtb.log)"
head -20 /tmp/a64_nodtb.log