#!/bin/sh
# Snapshot the prepared rootfs and collect startup/process evidence, not a gfx test.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tree=${1:-/root/m7332-stock-analysis/rootfs-full}
work=$(mktemp -d /root/ui-diagnose.XXXXXX)
echo "Work directory: $work"
ps -eo pid,args | grep '[q]emu-system-arm' || true
cp -a "$tree" "$work/rootfs"
# Remove only the known test launcher in this private copy.
sed -i '/^echo "starting dfbtest"/d; /^\/dfbtest &$/d' "$work/rootfs/etc/rc.d/rc.local"
cat >"$work/rootfs/ui-diag" <<'EOF'
#!/bin/sh
sleep 65
echo UI_DIAG_BEGIN
# The stock tree has no busybox; enumerate /proc even if its ps symlink is broken.
/bin/ps 2>/dev/null || true
for p in /proc/[0-9]*; do
    name=$(cat "$p/comm" 2>/dev/null) || continue
    echo "UI_PS ${p##*/} $name"
done
for p in /proc/[0-9]*; do
    name=$(cat "$p/comm" 2>/dev/null) || continue
    case "$name" in
      *app_man*|*hisense*|*tvmain*|*boot_anim*|*m7332*|*mi_daemon*|*SystemService*)
        echo "UI_PROC $p $name"
        echo "exe=$(readlink "$p/exe")"
        cat "$p/status" "$p/wchan" 2>/dev/null
        ls -l "$p/fd" 2>/dev/null
        ;;
    esac
done
for f in /usr/local/scripts/start-hisense.sh /usr/local/bin/boot_animation /usr/local/bin/tvmain /APPS/channelA /APPS/channelB /vendor/lib/utopia/libmi_mw.so /vendor/tvconfig/config/apollo/Customization3RDFunc.ini; do
    ls -ld "$f" 2>&1
done
echo UI_DIAG_END
EOF
chmod +x "$work/rootfs/ui-diag"
sed -i '/^exec \/sbin\/init/i /ui-diag \&' "$work/rootfs/init"
python3 "$here/make-initrd.py" "$work/rootfs" "$work/initrd.gz" >"$work/initrd.log" 2>&1
dump=${DUMP:-/mnt/g/tvdump/extract}
blacklist=mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module
status=0
M7332_FB_CAPTURE="$work/frame.ppm" timeout 110s "${QEMU:-/root/qemu-m7332-build/qemu-system-arm}" \
    -M m7332 -m 500M -smp 4 -kernel "$dump/kernel_b.bin" -dtb "$dump/dtb.bin" \
    -initrd "$work/initrd.gz" -append "console=ttyS0,115200 loglevel=7 initcall_blacklist=$blacklist" \
    -nic none -display none -serial stdio -monitor none -no-reboot \
    </dev/null >"$work/serial" 2>"$work/host" || status=$?
[ "$status" = 0 ] || [ "$status" = 124 ] || exit "$status"
sed -n '/UI_DIAG_BEGIN/,/UI_DIAG_END/p' "$work/serial"
echo "Evidence: $work"
