#!/bin/sh
# Boot the dumped stock VIDAA kernel with the dumped rootfs as an initramfs.
#
# Requires the custom QEMU machine built by build-m7332.sh and the carved
# partitions from the eMMC dump. No network or TV access is needed.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
dump=${DUMP:-/mnt/g/tvdump/extract}
work=${WORK:-/root/m7332-stock-analysis}
qemu=${QEMU:-/root/qemu-m7332-build/qemu-system-arm}
memory=${MEMORY:-500M}

kernel=$dump/kernel_b.bin
dtb=$dump/dtb.bin
rootfs=$dump/rootfs_b.bin
tree=$work/rootfs-full
initrd=$work/vidaa-rootfs-initrd.gz

for f in "$kernel" "$dtb" "$rootfs" "$qemu"; do
    [ -f "$f" ] || { echo "missing: $f" >&2; exit 1; }
done

mkdir -p "$work"
rm -rf "$tree"
unsquashfs -f -d "$tree" "$rootfs" >/dev/null

cat >"$tree/init" <<'EOF'
#!/bin/sh
echo 'VIDAA_STOCK_ROOTFS_INIT'
mount -t proc none /proc
mount -t sysfs none /sys
mkdir -p /dev/shm /dev/pts /var/run
mount -t tmpfs none /dev/shm
# devpts is not enabled in this vendor kernel; use a tmpfs so rcS can proceed.
mount -t tmpfs none /dev/pts
exec /sbin/init
EOF
chmod +x "$tree/init"

python3 "$here/make-initrd.py" "$tree" "$initrd"

# The vendor kernel ignores DT initrd properties; m7332.c injects initrd= into
# the ATAG command line. These initcalls need real MStar hardware and are
# blacklisted so the stock userspace can start under QEMU.
blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module

exec "$qemu" -M m7332 -m "$memory" -smp 4 \
    -kernel "$kernel" -dtb "$dtb" -initrd "$initrd" \
    -append "console=ttyS0,115200 loglevel=7 initcall_blacklist=$blacklist" \
    -nic none -display none -serial stdio -monitor none -no-reboot
