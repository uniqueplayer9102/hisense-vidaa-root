#!/bin/sh
# Cross-compile the DirectFB test against the vendor headers/libraries.
# Usage: build.sh DIRECTFB_SOURCE_DIR OUTPUT
set -eu

src=${1:?usage: $0 DIRECTFB_SOURCE_DIR OUTPUT}
out=${2:-dfbtest}
cross=${CROSS:-arm-linux-gnueabihf-}

cd "$(dirname "$0")"
out=$(realpath -m "$out")

# -nostartfiles avoids __libc_start_main@GLIBC_2.34 from the modern host
# toolchain; the TV ships glibc 2.31.
"${cross}gcc" -O2 -nostartfiles -Wl,-e,main -o "$out" dfbtest.c \
    -I "$src/include" -I "$src/lib" \
    -L "${TVLIB:-/root/tvrootfs/mslib}" -Wl,--allow-shlib-undefined \
    -l:libdirectfb-1.4.so.0.2.0 -l:libdirect-1.4.so.0.2.0 \
    -l:libfusion-1.4.so.0.2.0
echo "built $out"
