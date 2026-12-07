#!/bin/sh
# Experimental: boot the stock kernel with a guest /dev/fb0 and capture the
# framebuffer to a PPM image. Requires the prepared 4.19 MStar kernel tree
# used by fbmodule/Makefile and the dumped eMMC image for the extra partitions.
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
fbdir=$work/fbmodule

[ -f "$qemu" ] || { echo "missing QEMU: $qemu" >&2; exit 1; }
[ -f "$image" ] || { echo "missing eMMC dump: $image" >&2; exit 1; }
[ -f "$kdir/Makefile" ] || { echo "missing prepared kernel: $kdir" >&2; exit 1; }

# kbuild cannot handle spaces in M=; build from a path without spaces.
rm -rf "$fbdir"; mkdir -p "$fbdir"
cp "$here/fbmodule/m7332_fb.c" "$fbdir/"
sed "s|^KDIR ?=.*|KDIR ?= $kdir|" "$here/fbmodule/Makefile" > "$fbdir/Makefile"
make -C "$fbdir" >/dev/null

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
echo "insmod_fb_rc=$?"
cat /proc/fb
exec /sbin/init
EOF
chmod +x "$tree/init"

cp "$fbdir/m7332_fb.ko" "$tree/basic/modules/"

# The TV copies mslib into /basic/lib at boot and creates SONAME links.
cp -a "$tree/mslib/." "$tree/basic/lib/"
for f in "$tree"/basic/lib/lib*.so.*.*; do
    [ -f "$f" ] || continue
    soname=$(printf '%s\n' "$f" | sed -E 's/^(.*\.so\.[0-9]+).*/\1/')
    [ -e "$soname" ] || ln -s "$(basename "$f")" "$soname"
done

# Mount targets that normally come from eMMC partitions.
for spec in '435457 245760 /vendor/lib' '681217 194560 /application' '1144065 40960 /config'; do
    set -- $spec; start=$1; sectors=$2; dest=$3
    lo=$(losetup -f --show -o $((start * 512)) --sizelimit $((sectors * 512)) "$image")
    m=$(mktemp -d /root/m7332-part.XXXXXX)
    mount -o ro "$lo" "$m"
    mkdir -p "$tree$dest"
    cp -a "$m/." "$tree$dest/"
    umount "$m"
    losetup -d "$lo"
    rmdir "$m"
done

python3 "$here/make-initrd.py" "$tree" "$initrd"

# The framebuffer lives at 0x38000000; limit the kernel's RAM so it stays free.
exec env M7332_FB_CAPTURE="$capture" "$qemu" \
    -M m7332 -m 500M -smp 4 \
    -kernel "$dump/kernel_b.bin" -dtb "$dump/dtb.bin" -initrd "$initrd" \
    -append 'console=ttyS0,115200 loglevel=7 mem=380M initcall_blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module' \
    -nic none -display none -serial stdio -monitor none -no-reboot
