#!/bin/sh
# Experimental: boot the stock kernel with a guest /dev/fb0, stub the MStar MI
# interfaces VIDAA's DirectFB expects, and capture the framebuffer to a PPM.
# Requires the prepared 4.19 MStar kernel tree used by the fbmodule/fakemik
# Makefiles and the dumped eMMC image for the extra partitions.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
dump=${DUMP:-/mnt/g/tvdump/extract}
image=${IMAGE:-/mnt/g/tvdump/mmcblk0.img}
work=${WORK:-/root/m7332-stock-analysis}
qemu=${QEMU:-/root/qemu-m7332-build/qemu-system-arm}
kdir=${KDIR:-/root/mitv-kernel/kernel}
capture=${CAPTURE:-$work/frame.ppm}

tree=$work/rootfs-ui
initrd=$work/vidaa-ui-initrd.gz

[ -f "$qemu" ] || { echo "missing QEMU: $qemu" >&2; exit 1; }
[ -f "$image" ] || { echo "missing eMMC dump: $image" >&2; exit 1; }
[ -f "$kdir/Makefile" ] || { echo "missing prepared kernel: $kdir" >&2; exit 1; }

# kbuild cannot handle spaces in M=; build modules from paths without spaces.
for module in fbmodule fakemik; do
    rm -rf "$work/$module"
    mkdir -p "$work/$module"
    cp "$here/$module/"* "$work/$module/"
    sed "s|^KDIR ?=.*|KDIR ?= $kdir|" "$here/$module/Makefile" > "$work/$module/Makefile"
    make -C "$work/$module" >/dev/null
done

# LD_PRELOAD stub for MI_SYS_Init / MI_DISP_* (userspace side).
make -C "$here/fakemi" >/dev/null

rm -rf "$tree"
unsquashfs -f -d "$tree" "$dump/rootfs_b.bin" >/dev/null

cat >"$tree/init" <<'EOF'
#!/bin/sh
echo 'VIDAA_STOCK_ROOTFS_INIT'
mount -t proc none /proc
mount -t sysfs none /sys
mkdir -p /dev/shm /dev/pts /var/run
mount -t tmpfs none /dev/shm
mount -t tmpfs none /dev/pts

insmod /basic/modules/m7332_fb.ko
insmod /basic/modules/fake_mik.ko
mkdir -p /dev/mik
maj=$(awk '$2=="mik" {print $1}' /proc/devices)
[ -n "$maj" ] && mknod /dev/mik/sys c "$maj" 0
chmod 666 /dev/mik/sys 2>/dev/null
echo "fake_mik_major=$maj"

cat /proc/fb
export LD_PRELOAD=/basic/lib/libfakemi.so
exec /sbin/init
EOF
chmod +x "$tree/init"

cp "$work/fbmodule/m7332_fb.ko" "$tree/basic/modules/"
cp "$work/fakemik/fake_mik.ko" "$tree/basic/modules/"
cp "$here/fakemi/libfakemi.so" "$tree/basic/lib/"

# The TV copies mslib into /basic/lib at boot and creates SONAME links.
cp -a "$tree/mslib/." "$tree/basic/lib/"
for f in "$tree"/basic/lib/lib*.so.*.*; do
    [ -f "$f" ] || continue
    soname=$(printf '%s\n' "$f" | sed -E 's/^(.*\.so\.[0-9]+).*/\1/')
    [ -e "$soname" ] || ln -s "$(basename "$f")" "$soname"
done

# Mount targets that normally come from eMMC partitions. p21 has libmi_mw,
# p37 /usr/local (start-hisense.sh, systemserver, boot_animation, tvmain),
# p38 /opt (hisenseUI). Set APPS=1 to also include p41 (/APPS web assets);
# it is large and pushes the initrd to roughly 1.1 GiB.
parts='435457 245760 /vendor/lib
681217 194560 /application
1144065 40960 /config
353537 81920 /vendor/lib/utopia
1671427 491520 /usr/local
2162947 1331200 /opt'
[ "${APPS:-0}" = 1 ] && parts="$parts
4497667 1228800 /APPS"
printf '%s\n' "$parts" | while read -r start sectors dest; do
    lo=$(losetup -f --show -o $((start * 512)) --sizelimit $((sectors * 512)) "$image")
    m=$(mktemp -d /root/m7332-part.XXXXXX)
    mount -o ro "$lo" "$m"
    mkdir -p "$tree$dest"
    cp -a "$m/." "$tree$dest/"
    umount "$m"
    losetup -d "$lo"
    rmdir "$m"
done

sh "$here/prepare-model-config.sh" "$tree" "$image"

# Optional hook: EXTRA_SETUP=/path/script runs with the assembled tree as $1
# just before the initrd is packed, for private diagnostics.
if [ -n "${EXTRA_SETUP:-}" ]; then
    sh "$EXTRA_SETUP" "$tree"
fi

# Avoid two crashes in hardware-only paths that are unrelated to DirectFB:
#   - mik.ko registers a char device then fails, leaving a stale cdev owner
#   - zram uses the MZC/lens hardware compressor and NULL-derefs
sed -i 's|^insmod /lib/modules/mik.ko|#insmod /lib/modules/mik.ko|' \
    "$tree/etc/init.d/rcS.utopia.linux"
sed -i 's|^if \[ ! -f /tmp/zram_enable \]; then|if false; then|' \
    "$tree/etc/rc.d/rc.local"

# The vendor DirectFB ships only a devmem system module (no fbdev), so keep
# the TV's own directfbrc. `patch-dfb.py` is available for experiments that
# bypass the MI display checks, but is not applied by default.

python3 "$here/make-initrd.py" "$tree" "$initrd"

# The board is a 3 GiB M7332; the framebuffer RAM sits at 0xf0000000,
# outside the kernel's memory bank (see M7332_FB_PHYS in m7332.c).
# SERIAL_FILE redirects the guest console to a file instead of stdio, and
# TIMEOUT bounds the boot (the guest never powers off on its own).
set -- env M7332_FB_CAPTURE="$capture" "$qemu" \
    -M m7332 -m 3072M -smp 4 \
    -kernel "$dump/kernel_b.bin" -dtb "$dump/dtb.bin" -initrd "$initrd" \
    -append 'console=ttyS0,115200 loglevel=7 initcall_blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module' \
    -nic none -display none -monitor none -no-reboot
if [ -n "${SERIAL_FILE:-}" ]; then
    set -- "$@" -serial file:"$SERIAL_FILE"
    echo "VIDAA serial log: $SERIAL_FILE"
else
    set -- "$@" -serial stdio
fi
if [ -n "${TIMEOUT:-}" ]; then
    echo "VIDAA boot timeout: ${TIMEOUT}s"
    set -- timeout "$TIMEOUT" "$@"
fi
exec "$@"
