#!/bin/sh
mkdir -p /root/tvrootfs/proc
mount -t proc proc /root/tvrootfs/proc 2>/dev/null
chroot /root/tvrootfs /openbox/bin/bash -c 'export PATH=/openbox/bin:/basic:/bin:/sbin:/usr/bin:/usr/sbin; echo PATH_OK; ls / | head -8; cat /proc/version; echo arithmetic: $((6*7))' 2>&1 | head -14
umount /root/tvrootfs/proc 2>/dev/null
