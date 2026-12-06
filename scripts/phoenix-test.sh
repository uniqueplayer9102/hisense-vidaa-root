#!/bin/sh
R=/root/tvemu
IMG=/mnt/g/tvdump/emu-work.img
mkdir -p $R/optm $R/usrlocalm
lo1=$(losetup -f --show -o $((2162947*512)) --sizelimit $((1331200*512)) $IMG)
lo2=$(losetup -f --show -o $((1671427*512)) --sizelimit $((491520*512)) $IMG)
mount -t ext4 -o ro $lo1 $R/optm
mount -t ext4 -o ro $lo2 $R/usrlocalm
echo MOUNTED
echo "=== phoenix -v ==="
chroot $R /optm/pkgs/tv.vidaa.app.phoenix/bin/phoenix -v 2>&1 | head -3
echo "=== phoenix -e ==="
chroot $R /openbox/bin/bash -c 'export LD_LIBRARY_PATH=/basic/lib:/usr/local/lib:/lib; /optm/pkgs/tv.vidaa.app.phoenix/bin/phoenix -e "console.log(\"PHOENIX_ARM_OK\", process.version, process.arch)"' 2>&1 | head -5
echo "=== services ==="
ls $R/optm/pkgs/ | grep jsservice | head -3
umount $R/optm $R/usrlocalm 2>/dev/null
losetup -d $lo1 2>/dev/null; losetup -d $lo2 2>/dev/null
echo done
