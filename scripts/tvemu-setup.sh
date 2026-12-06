#!/bin/sh
R=/root/tvemu
IMG=/mnt/g/tvdump/emu-work.img
CSV=/mnt/g/tvdump/parts.csv

for l in $(losetup -a 2>/dev/null | grep emu-work | cut -d: -f1); do losetup -d "$l" 2>/dev/null; done
umount -R "$R" 2>/dev/null
rm -rf "$R"
cp -a /root/tvrootfs "$R"

i=1
tail -n +2 "$CSV" | while IFS=, read name start sectors; do
  name=$(echo "$name" | tr -d '"'); start=$(echo "$start" | tr -d '"'); sectors=$(echo "$sectors" | tr -d '"')
  lo=$(losetup -f --show -o $((start*512)) --sizelimit $((sectors*512)) "$IMG" 2>/dev/null) || continue
  echo "$name $lo"
done > /root/loops3.txt

mkdir -p "$R/devpts" "$R/proc" "$R/sys" "$R/tmp" "$R/dev/shm" "$R/run"
mountpoint -q "$R/dev" || mount -t tmpfs tmpfs "$R/dev"
while read name lo; do ln -sf "$lo" "$R/dev/$name"; done < /root/loops3.txt
for d in null:1:3 zero:1:5 random:1:8 urandom:1:9 tty:5:0 console:5:1; do
  n=${d%%:*}; rest=${d#*:}; ma=${rest%%:*}; mi=${rest#*:}
  [ -e "$R/dev/$n" ] || mknod "$R/dev/$n" c $ma $mi 2>/dev/null; chmod 666 "$R/dev/$n" 2>/dev/null
done
mountpoint -q "$R/proc" || mount -t proc proc "$R/proc"
mountpoint -q "$R/sys" || mount -t sysfs sys "$R/sys"
touch "$R/proc/boottime" 2>/dev/null
mkdir -p "$R/dev/shm/shm_tmp" "$R/var/local"
[ -e "$R/bin/sh" ] || { mkdir -p "$R/bin"; ln -s /openbox/bin/bash "$R/bin/sh"; }

# link tv busybox applets (multicall, argv[0]-based)
[ -e "$R/bin/sh" ] || { mkdir -p "$R/bin"; ln -s /openbox/bin/bash "$R/bin/sh"; }
for a in mount umount sed grep awk sleep insmod touch chown chmod sync ln mkdir cat df find head tail wc ps kill setsid nohup sh; do
  ln -sf tvbusybox "$R/openbox/bin/$a"
  ln -sf ../openbox/bin/tvbusybox "$R/bin/$a"
done
echo "linked applets: $(ls -l $R/openbox/bin | grep -c 'tvbusybox')"

# vendor shared libraries from /usr/local + /opt so /basic services can load
mkdir -p "$R/basic/lib"
for d in usrlocal opt; do
  [ -d "$R/$d" ] || continue
  for lib in $(find "$R/$d" -name '*.so*' -maxdepth 3 2>/dev/null); do
    b=$(basename "$lib")
    [ -e "$R/basic/lib/$b" ] || ln -sf "$lib" "$R/basic/lib/$b" 2>/dev/null
  done
done
echo "libs linked: $(ls "$R/basic/lib" 2>/dev/null | wc -l)"
# vendor shared libs from the p37/p38 images (persist across the run)
mkdir -p "$R/basic/lib"
for pair in '1671427 491520 usrlocal' '2162947 1331200 opt'; do
  set -- $pair; o=$(( $1*512 )); s=$(( $2*512 )); m=/mnt/$3
  mkdir -p $m; lo=$(losetup -f --show -o $o --sizelimit $s /mnt/g/tvdump/emu-work.img 2>/dev/null) || continue
  mount -t ext4 -o ro $lo $m 2>/dev/null && cp -a $m/lib/*.so* $m/lib/*/*.so* "$R/basic/lib" 2>/dev/null
  umount $m 2>/dev/null; losetup -d $lo 2>/dev/null
done
# mslib (libpng12 etc.) from the p19 rootfs squashfs
mkdir -p /mnt/rootfs19
lo=$(losetup -f --show -o $((206081*512)) --sizelimit $((73728*512)) /mnt/g/tvdump/emu-work.img 2>/dev/null)
if [ -n "$lo" ]; then
  mount -t squashfs -o ro $lo /mnt/rootfs19 2>/dev/null && cp -a /mnt/rootfs19/mslib/. "$R/basic/lib/" 2>/dev/null
  umount /mnt/rootfs19 2>/dev/null; losetup -d $lo 2>/dev/null
fi
echo "libs total: $(ls "$R/basic/lib" | wc -l)"

echo "=== running rcS (90s) ==="
timeout -k 5 90 chroot "$R" /openbox/bin/bash -c 'export PATH=/openbox/bin:/basic:/bin:/sbin:/usr/bin:/usr/sbin; /etc/init.d/rcS' > /root/tvemu_boot3.log 2>&1
echo "rcS exit: $?"
echo "=== log (filtered) ==="
grep -vE 'boottime: No such file|sleep: command not found' /root/tvemu_boot3.log | head -100

echo "=== mounted inside during run? leftover procs ==="
ps w | grep -F "$R" | grep -v grep | head -10
pkill -f "$R" 2>/dev/null
sleep 1
umount -R "$R" 2>/dev/null
for l in $(losetup -a 2>/dev/null | grep emu-work | cut -d: -f1); do losetup -d "$l" 2>/dev/null; done
echo "=== done ==="
