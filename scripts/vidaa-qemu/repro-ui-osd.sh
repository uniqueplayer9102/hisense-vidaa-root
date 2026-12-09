#!/bin/sh
# Usage: sh repro-ui-osd.sh UI_INITRD.gz [ui|test] [seconds]
# Does not modify the original rootfs, initrd, shared build, or QEMU.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
input=${1:?provide UI initrd}
mode=${2:-ui}
seconds=${3:-180}
cross=${CROSS:-arm-linux-gnueabihf-}
mi_headers=${MI_HEADER_DIR:-/home/uni/mi_includes/mi_header}
case "$mode" in ui|test) ;; *) echo 'mode must be ui or test' >&2; exit 1 ;; esac
ps -eo pid,args | grep '[q]emu-system-arm' || true
work=$(mktemp -d /root/osd-repro.XXXXXX)
echo "Work directory: $work"
cp "$here/fakemi/Makefile" "$here/fakemi/fake_mi.c" \
   "$here/fakemi/soft_osd.c" "$here/fakemi/gen_osd_stubs.py" "$work/"
make -C "$work" CROSS="$cross" MI_HEADER_DIR="$mi_headers" >"$work/build.log" 2>&1
mkdir -p "$work/replacements/basic/lib"
cp "$work/libsoftosd.so" "$work/replacements/basic/lib/libsoftosd.so"
if [ "$mode" = test ]; then
    "${cross}gcc" -O2 -I"$mi_headers" \
        "$here/fakemi/osd_test.c" -L"$work" -lsoftosd \
        -o "$work/replacements/osdtest"
    python3 "$here/elf-retarget-ver.py" "$work/replacements/osdtest" \
        __libc_start_main GLIBC_2.34 GLIBC_2.4
    cat >"$work/replacements/init" <<'EOF'
#!/bin/sh
mount -t proc none /proc
mount -t sysfs none /sys
insmod /basic/modules/m7332_fb.ko
export LD_LIBRARY_PATH=/basic/lib:/lib
export LD_PRELOAD=/basic/lib/libsoftosd.so
/osdtest
echo "OSDTEST: exit=$?"
exec sleep 300
EOF
    chmod 755 "$work/replacements/init" "$work/replacements/osdtest"
fi
python3 "$here/patch-initrd.py" "$input" "$work/replacements" "$work/initrd.gz" \
    >"$work/initrd.log" 2>&1
status=0
M7332_FB_CAPTURE="$work/frame.ppm" M7332_FB_CAPTURE_ALL=1 \
timeout "${seconds}s" "${QEMU:-/root/qemu-m7332-build/qemu-system-arm}" \
    -M m7332 -m 3072M -smp 4 \
    -kernel "${DUMP:-/mnt/g/tvdump/extract}/kernel_b.bin" \
    -dtb "${DUMP:-/mnt/g/tvdump/extract}/dtb.bin" -initrd "$work/initrd.gz" \
    -append 'console=ttyS0,115200 loglevel=7 initcall_blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module' \
    -nic none -display none -serial "file:$work/serial" -monitor none -no-reboot \
    </dev/null >"$work/host" 2>&1 || status=$?
[ "$status" = 0 ] || [ "$status" = 124 ] || exit "$status"
grep -E 'SOFTOSD|OSDTEST' "$work/serial" | tail -60 || true
sha256sum "$work"/frame.ppm-*.ppm
if [ "$mode" = test ]; then
    grep -q 'OSDTEST: PASS' "$work/serial"
fi
