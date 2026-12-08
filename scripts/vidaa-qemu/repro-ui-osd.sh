#!/bin/sh
# Usage: sh repro-ui-osd.sh UI_INITRD.gz [ui|test] [seconds]
# Does not modify the original rootfs, initrd, shared build, or QEMU.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
input=${1:?provide UI initrd}
mode=${2:-ui}
seconds=${3:-180}
case "$mode" in ui|test) ;; *) echo 'mode must be ui or test' >&2; exit 1 ;; esac
ps -eo pid,args | grep '[q]emu-system-arm' || true
work=$(mktemp -d /root/osd-repro.XXXXXX)
echo "Work directory: $work"
cp "$here/fakemi/Makefile" "$here/fakemi/fake_mi.c" \
   "$here/fakemi/soft_osd.c" "$here/fakemi/gen_osd_stubs.py" "$work/"
make -C "$work" >"$work/build.log" 2>&1
mkdir -p "$work/replacements/basic/lib"
cp "$work/libsoftosd.so" "$work/replacements/basic/lib/libsoftosd.so"
if [ "$mode" = test ]; then
    arm-linux-gnueabihf-gcc -O2 -I/home/uni/mi_includes/mi_header \
        "$here/fakemi/osd_test.c" -L"$work" -lsoftosd \
        -o "$work/replacements/osdtest"
    python3 "$here/elf-retarget-ver.py" "$work/replacements/osdtest" \
        __libc_start_main GLIBC_2.34 GLIBC_2.4
    # elf-retarget-ver.py may leave the now-unused libc version-need entry
    # when ld-linux is the first dependency. Retarget that entry too.
    python3 - "$work/replacements/osdtest" "$here" <<'PY'
import sys, struct
sys.path.insert(0, sys.argv[2])
import importlib
helper = importlib.import_module("elf-retarget-ver")
path = sys.argv[1]
data = bytearray(open(path, "rb").read())
secs = {s["sname"]: s for s in helper.sections(data)}
strings = secs[".dynstr"]["offset"]
pos = secs[".gnu.version_r"]["offset"]
while True:
    _, count, _, aux_offset, next_offset = struct.unpack_from("<HHIII", data, pos)
    aux = pos + aux_offset
    for _ in range(count):
        name_offset = struct.unpack_from("<I", data, aux + 8)[0]
        start = strings + name_offset
        end = data.index(0, start)
        if data[start:end] == b"GLIBC_2.34":
            name = b"GLIBC_2.4"
            value = 0
            for byte in name:
                value = (value << 4) + byte
                high = value & 0xf0000000
                value ^= high >> 24
                value &= ~high
            struct.pack_into("<I", data, aux, value)
            data[start:end] = name.ljust(end - start, b"\0")
        aux += struct.unpack_from("<I", data, aux + 12)[0]
    if not next_offset:
        break
    pos += next_offset
open(path, "wb").write(data)
PY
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
    -append 'console=ttyS0,115200 loglevel=7 memmap=33M$0x38000000 initcall_blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module' \
    -nic none -display none -serial "file:$work/serial" -monitor none -no-reboot \
    </dev/null >"$work/host" 2>&1 || status=$?
[ "$status" = 0 ] || [ "$status" = 124 ] || exit "$status"
grep -E 'SOFTOSD|OSDTEST' "$work/serial" | tail -60 || true
sha256sum "$work"/frame.ppm-*.ppm
if [ "$mode" = test ]; then
    grep -q 'OSDTEST: PASS' "$work/serial"
fi
