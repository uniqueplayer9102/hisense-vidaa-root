#!/bin/sh
# Build the open-source DirectFB fbdev system module for the TV's vendor
# DirectFB. Extracts nothing itself: point it at a checkout of Hisense's
# SmartTV-SeriesVidaaU7_NT tree (or a partial copy of the DirectFB source).
#
# Usage: build-fbdev-system.sh DIRECTFB_SRC DIRECTFB_CFG OUTPUT
#   DIRECTFB_SRC  .../directfb_1.4.2/1.4.2
#   DIRECTFB_CFG  .../directfb/Config_mt53
#   OUTPUT        output directory (gets libdirectfb_fbdev.so)
set -eu

src=${1:?usage: $0 DIRECTFB_SRC DIRECTFB_CFG OUTPUT}
cfg=${2:?usage: $0 DIRECTFB_SRC DIRECTFB_CFG OUTPUT}
out=${3:?usage: $0 DIRECTFB_SRC DIRECTFB_CFG OUTPUT}
cross=${CROSS:-arm-linux-gnueabihf-}
tvlib=${TVLIB:-/root/tvrootfs/mslib}

work=$(mktemp -d /root/dfbsys.XXXXXX)
trap 'rm -rf "$work"' EXIT

cp -a "$src/include" "$src/lib" "$src/src" "$src/systems" "$work/"
cp "$cfg/config.h" "$work/config.h"
mkdir -p "$work/direct" "$work/fusion"
cp "$cfg/direct/build.h" "$work/direct/"
cp "$cfg/fusion/build.h" "$work/fusion/"

cd "$work"
cflags="-O2 -fPIC -DHAVE_CONFIG_H -DLINUX_2_6 -DPAGE_SHIFT=12 \
-D_CPU_LITTLE_ENDIAN_ -DNDEBUG -I. -Iinclude -Ilib -Isrc -Idirect -Ifusion \
-Isystems/fbdev"

# The generic fbdev layer callbacks predate MediaTek's extra lock argument in
# the core headers. The extra argument is caller-provided only, so ignoring
# it is ABI-safe on ARM EABI.
"${cross}gcc" $cflags -Wno-incompatible-pointer-types \
    -c systems/fbdev/fbdev.c -o fbdev.o
for f in fbdev_surface_pool.c surfacemanager.c vt.c agp.c; do
    "${cross}gcc" $cflags -c "systems/fbdev/$f" -o "${f%.c}.o"
done

"${cross}gcc" -shared -o libdirectfb_fbdev.so \
    fbdev.o fbdev_surface_pool.o surfacemanager.o vt.o agp.o \
    -L"$tvlib" -l:libdirect-1.4.so.0.2.0 -l:libfusion-1.4.so.0.2.0 \
    -Wl,--allow-shlib-undefined

mkdir -p "$out"
cp libdirectfb_fbdev.so "$out/"
echo "built $out/libdirectfb_fbdev.so"
