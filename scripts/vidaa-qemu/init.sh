#!/bin/busybox sh

export PATH=/bin
/bin/busybox --install -s /bin

rescue() {
    echo "VIDAA setup: $*"
    echo "Dropping into the initramfs shell. Use Ctrl+A, then X to quit QEMU."
    setsid -c /bin/busybox sh -i </dev/ttyAMA0 >/dev/ttyAMA0 2>&1
    exec poweroff -f
}

mount_read_only() {
    part=$1
    filesystem=$2
    target="/newroot$3"
    options=ro,nodev
    [ "$filesystem" != ext4 ] || options=$options,noload
    if ! mkdir -p "$target" || ! mount -t "$filesystem" -o "$options" "/dev/vda$part" "$target"; then
        echo "VIDAA setup: could not mount partition $part at $3"
    fi
}

mkdir -p /proc /sys /lower /upper /newroot
mount -t proc proc /proc || rescue 'cannot mount proc'
mount -t sysfs sysfs /sys || rescue 'cannot mount sysfs'
mount -t devtmpfs devtmpfs /dev || rescue 'cannot mount devtmpfs'

mode=shell
root_partition=19
for arg in $(cat /proc/cmdline); do
    case "$arg" in
        vidaa.mode=boot) mode=boot ;;
        bootflag=1) root_partition=20 ;;
    esac
done

for module in /modules/*.ko; do
    case "$module" in
        *-binder_linux.ko) insmod "$module" devices=binder,hwbinder,vndbinder ;;
        *) insmod "$module" ;;
    esac || rescue "could not load $module"
done

attempt=0
while [ ! -b "/dev/vda$root_partition" ] && [ "$attempt" -lt 10 ]; do
    sleep 1
    attempt=$((attempt + 1))
done
[ -b "/dev/vda$root_partition" ] || {
    cat /proc/partitions
    rescue "could not find eMMC partition $root_partition"
}
mount -t squashfs -o ro "/dev/vda$root_partition" /lower || rescue 'cannot mount the VIDAA rootfs'
mount -t tmpfs tmpfs /upper || rescue 'cannot mount the rootfs scratch space'
mkdir -p /upper/root /upper/work
mount -t overlay -o lowerdir=/lower,upperdir=/upper/root,workdir=/upper/work overlay /newroot ||
    rescue 'cannot create the writable VIDAA root'

# VIDAA expects the original device names for both shell tools and rcS.
ln -s vda /dev/mmcblk0
for device in /dev/vda[0-9]*; do
    ln -s "${device##*/}" "/dev/mmcblk0p${device#/dev/vda}"
done
ln -s "vda$root_partition" /dev/root
ln -sf ttyAMA0 /dev/ttyS0
mkdir -p /dev/pts /dev/shm /dev/lo /newroot/run /newroot/emu
mount -t devpts -o gid=5,mode=620 devpts /dev/pts || rescue 'cannot mount devpts'
mount -t tmpfs -o mode=1777 tmpfs /dev/shm || rescue 'cannot mount /dev/shm'
mkdir -m 1777 /dev/shm/shm_tmp
cp /bin/busybox /guest/console /newroot/emu/ || rescue 'cannot install the serial console'

# Populate the runtime mounts that the factory init normally opens through
# the MStar-specific loader. The VM uses the filesystems in the dump directly.
mount_read_only 23 ext4 /application
mount_read_only 22 ext4 /vendor/lib
mount_read_only 21 ext4 /vendor/lib/utopia
mount_read_only 24 squashfs /3rd
mount_read_only 37 ext4 /usr/local
mount_read_only 38 ext4 /opt

if [ "$mode" = shell ]; then
    mount_read_only 17 ext4 /certificate
    mount_read_only 26 ext4 /config
    mount_read_only 26 ext4 /vendor/tvconfig/config
    mount_read_only 27 ext4 /data
    mount_read_only 28 ext4 /cache
    mount_read_only 33 ext4 /hidata/critical
    mount_read_only 34 ext4 /hidata/factory
    mount_read_only 35 ext4 /var/tvservice
    mount_read_only 36 ext4 /hidata/model
    mount_read_only 39 ext4 /var/local
    mount_read_only 40 ext4 /serialdata
    mount_read_only 41 ext4 /APPS
    mount_read_only 42 ext4 /OAD
else
    # The bootstrap already mounted these; let rcS keep the prepared /dev/shm.
    sed -i '/[[:space:]]\(\/sys\|\/dev\/shm\)[[:space:]]/d' /newroot/etc/fstab ||
        rescue 'cannot update fstab for the VM'
    # Use the kernel console's SysV ID so init does not spawn a second getty.
    sed -i '/^1:/c\AMA0:012345:respawn:/emu/busybox getty -L -i -n -l /emu/console 115200 ttyAMA0 vt100' \
        /newroot/etc/inittab || rescue 'cannot configure the serial console'
fi

echo "VIDAA: mounted firmware root from eMMC partition $root_partition (mode: $mode)"
for filesystem in sys proc dev; do
    mount --move "/$filesystem" "/newroot/$filesystem" || rescue "cannot move /$filesystem to the guest root"
done

if [ "$mode" = boot ]; then
    exec switch_root /newroot /sbin/init
fi
exec switch_root /newroot /emu/console --poweroff
