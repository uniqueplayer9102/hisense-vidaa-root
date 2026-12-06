#!/bin/sh
Z=/mnt/g/tvdump/extract/zImage.bin
DTB=/mnt/g/tvdump/extract/dtb.bin

echo "===== virt + dtb, 25s, capture serial ====="
timeout 25 qemu-system-arm -M virt -cpu cortex-a15 -m 1024 \
  -nographic -no-reboot -display none -audiodev none,id=a0 \
  -dtb "$DTB" -kernel "$Z" \
  -append "console=ttyAMA0 earlycon ignore_loglevel" > /tmp/virt_dtb.log 2>&1
echo "exit: $? size: $(wc -c < /tmp/virt_dtb.log)"
head -20 /tmp/virt_dtb.log

echo "===== vexpress-a9 + dtb, 25s ====="
timeout 25 qemu-system-arm -M vexpress-a9 -cpu cortex-a9 -m 1024 \
  -nographic -no-reboot -display none -audiodev none,id=a0 \
  -dtb "$DTB" -kernel "$Z" \
  -append "console=ttyAMA0 earlycon ignore_loglevel" > /tmp/vex_dtb.log 2>&1
echo "exit: $? size: $(wc -c < /tmp/vex_dtb.log)"
head -20 /tmp/vex_dtb.log