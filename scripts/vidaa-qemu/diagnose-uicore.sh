#!/bin/sh
# Answer "why did sdkCore/hisenseUI abort?" for one bounded UI boot.
#
# run-ui.sh normally starts the stock Hisense launchers, which send the UI's
# own stderr to /dev/null; the only surviving evidence is the kernel's core
# message, which carries no backtrace. This script assembles the normal UI
# tree, then (in that private copy only):
#
#   * enables the preload's fatal-signal logger (VIDAA_CRASH_LOG=1), which
#     prints signal/code/address/PC/LR/SP and /proc/self/maps to /dev/kmsg,
#   * un-redirects start-hisense.sh and startgui.sh to /dev/uicore.log and
#     mirrors that file to the serial console,
#   * boots under a timeout and prints the collected evidence.
#
# Nothing outside the unique work directory is modified; the eMMC dump is
# only ever loop-mounted read-only.
#
# Usage: sh diagnose-uicore.sh [WORK_DIR]     (default /root/uicore.<mktemp>)
#   TIMEOUT=300 ../ APPS=1 ... are honoured as for run-ui.sh.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=${1:-}
[ -n "$work" ] || work=$(mktemp -d /root/uicore.XXXXXX)
mkdir -p "$work"
serial=$work/serial
capture=$work/frame.ppm

echo "Work directory: $work"
ps -eo pid,args 2>/dev/null | grep '[q]emu-system-arm' || true

# ---------------------------------------------------------------- guest hook
# Runs with the assembled rootfs tree as $1, before the initrd is packed.
cat >"$work/guest-setup.sh" <<'EOF'
set -eu
tree=$1

# 1. Keep the UI's own diagnostics instead of /dev/null.
for f in usr/local/scripts/start-hisense.sh opt/hisenseUI/startgui.sh; do
    [ -f "$tree/$f" ] || continue
    sed -i 's#/dev/null#/dev/uicore.log#g' "$tree/$f"
done

# 2. Arm the preload's crash logger. Works because these launchers inherit
#    LD_PRELOAD=/basic/lib/libfakemi.so from the init script.
for f in usr/local/scripts/start-hisense.sh opt/hisenseUI/startgui.sh; do
    [ -f "$tree/$f" ] || continue
    grep -q VIDAA_CRASH_LOG "$tree/$f" ||
        sed -i '1a export VIDAA_CRASH_LOG=1' "$tree/$f"
done
grep -q VIDAA_CRASH_LOG "$tree/init" ||
    sed -i '/^export LD_PRELOAD=/i export VIDAA_CRASH_LOG=1' "$tree/init"

# 3. Mirror /dev/uicore.log to the console for processes that cannot write
#    /dev/kmsg (the handler falls back to stderr).
cat >"$tree/ui-logwatch" <<'WATCH'
#!/bin/sh
n=0
while [ "$n" -lt 300 ]; do
    sleep 2
    n=$((n + 1))
    if [ -s /dev/uicore.log ]; then
        echo "UI_LOG_BEGIN"
        cat /dev/uicore.log 2>/dev/null || true
        echo "UI_LOG_END"
        : >/dev/uicore.log 2>/dev/null || true
    fi
done
WATCH
chmod +x "$tree/ui-logwatch"
sed -i '/^exec \/sbin\/init/i /ui-logwatch &' "$tree/init"
EOF

echo "Building the UI tree and booting (this takes several minutes)..."
status=0
EXTRA_SETUP="$work/guest-setup.sh" \
WORK="$work" CAPTURE="$capture" SERIAL_FILE="$serial" \
TIMEOUT="${TIMEOUT:-300}" \
    sh "$here/run-ui.sh" >>"$work/run.log" 2>&1 || status=$?
echo "run-ui exit: $status"
[ -f "$serial" ] || { echo "no serial log; see $work/run.log" >&2; exit 1; }

# --------------------------------------------------------------- the report
echo
echo "=== 1. Is the MI shim loaded in each UI process? ==="
grep -a 'SOFTOSD\[[0-9]*\]: loaded in' "$serial" | sed 's/^.*SOFTOSD/SOFTOSD/' | sort -u || true

echo
echo "=== 2. Fatal signals caught in-process (VIDAA_CRASH) ==="
if grep -aq VIDAA_CRASH "$serial"; then
    grep -a 'VIDAA_CRASH' "$serial" || true
    echo
    echo "--- memory maps of the crashing process (resolve pc/lr against these) ---"
    sed -n '/VIDAA_MAPS_BEGIN/,/VIDAA_MAPS_END/p' "$serial" | tr -d '\r' | head -80 || true
else
    echo "none: either no fatal signal, or the process did not inherit the preload."
    echo "check whether 'loaded in hisenseUI' appears in section 1."
fi

echo
echo "=== 3. Core files the guest saved (signal number is in the name) ==="
grep -a 'core_sig\|Start to save\|Finished coredump' "$serial" | tail -20 || true

echo
echo "=== 4. DirectFB / MMA / OSD markers ==="
for p in 'mma_alloc' 'MMA_Alloc' '_dfb_mma_alloc' 'AllocateIommuMemory' \
         'Could not mmap the framebuffer' 'No layers available' \
         'Get layer' 'DFB_INITED' 'received dfb inited' \
         'SurfaceCreate' 'FillRect' 'WindowFlip' 'present' 'flip'; do
    printf '%-34s %s\n' "$p:" "$(grep -a -c "$p" "$serial" || true)"
done

echo
echo "=== 5. Last unresolved file/config errors ==="
grep -aiE 'no such file|ENOENT|failed to open|cannot open|critical.ini|config.ini|tvservice|/var/local|serialdata' \
    "$serial" | tail -30 || true

echo
echo "=== 6. Tail of the console (unfiltered) ==="
tail -60 "$serial" || true

echo
echo "=== 7. Captured frames ==="
python3 - "$capture" <<'PY' || true
import glob, sys
files = sorted(glob.glob(sys.argv[1] + "*.ppm"))
print(len(files), "captured frames")
for p in files[-4:]:
    d = open(p, "rb").read()
    head, _, px = d.partition(b"\n255\n")
    w, h = (int(x) for x in head.split(b"\n")[1].split())
    q = len(px) // 4
    print(p, "%dx%d" % (w, h),
          "quarter-unique:", [len(set(px[i * q:(i + 1) * q])) for i in range(4)])
PY

echo
echo "Evidence kept in $work:"
echo "  $serial        full console log"
echo "  $capture-*.ppm captured framebuffer frames"
echo "  $work/run.log  build/boot output"
echo
echo "Next: convert a frame with"
echo "  python3 $here/ppm-to-png.py $capture-0000.ppm $work/frame.png"
