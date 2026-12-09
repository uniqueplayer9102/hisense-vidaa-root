#!/bin/sh
# Use a previously prepared dfbtest rootfs, without modifying that tree.
# Usage: sh repro-softosd.sh /root/m7332-stock-analysis/rootfs-full
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tree=${1:?provide a prepared dfbtest rootfs directory}
qemu=${QEMU:-/root/qemu-m7332-build/qemu-system-arm}
dump=${DUMP:-/mnt/g/tvdump/extract}
work=$(mktemp -d /root/gop-softosd.XXXXXX)
echo "Work directory: $work"
ps -eo pid,args | grep '[q]emu-system-arm' || true
cp "$here/fakemi/Makefile" "$here/fakemi/fake_mi.c" \
   "$here/fakemi/soft_osd.c" "$here/fakemi/gen_osd_stubs.py" "$work/"
make -C "$work" CROSS="${CROSS:-arm-linux-gnueabihf-}" \
   MI_HEADER_DIR="${MI_HEADER_DIR:-/home/uni/mi_includes/mi_header}" >"$work/build.log" 2>&1
cp -a "$tree" "$work/rootfs"
cp "$work/libsoftosd.so" "$work/rootfs/basic/lib/libsoftosd.so"
python3 "$here/make-initrd.py" "$work/rootfs" "$work/initrd.gz" \
    >"$work/initrd.log" 2>&1
blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module
status=0
M7332_FB_CAPTURE="$work/frame.ppm" M7332_FB_CAPTURE_ALL=1 \
timeout 85s "$qemu" -M m7332 -m 3072M -smp 4 \
    -kernel "$dump/kernel_b.bin" -dtb "$dump/dtb.bin" \
    -initrd "$work/initrd.gz" \
    -append "console=ttyS0,115200 loglevel=7 initcall_blacklist=$blacklist" \
    -nic none -display none -serial stdio -monitor none -no-reboot \
    </dev/null >"$work/serial" 2>"$work/host" || status=$?
[ "$status" = 0 ] || [ "$status" = 124 ] || exit "$status"
grep -E 'SOFTOSD|dfbtest:' "$work/serial" | tail -60
echo "Captures: $work/frame.ppm-*.ppm"
