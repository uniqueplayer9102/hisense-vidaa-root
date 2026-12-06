#!/bin/sh
# Build the experimental M7332 machine in a separate QEMU source checkout.
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "Usage: $0 QEMU_10.2.0_SOURCE [BUILD_DIRECTORY]" >&2
    exit 2
fi

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source=$(CDPATH= cd -- "$1" && pwd)
build=${2:-"$source/build-m7332"}

if [ "$(cat "$source/VERSION")" != 10.2.0 ]; then
    echo 'The M7332 board currently targets QEMU 10.2.0.' >&2
    exit 1
fi

cp "$here/m7332.c" "$source/hw/arm/m7332.c"
if ! grep -qx 'config M7332' "$source/hw/arm/Kconfig"; then
    cat >>"$source/hw/arm/Kconfig" <<'EOF'

config M7332
    bool
    depends on ARM && TCG
    select ARM_GIC
    select A9_GTIMER
    select ARM_MPTIMER
    select SERIAL_MM
    select UNIMP
EOF
fi
if ! grep -q "'CONFIG_M7332'" "$source/hw/arm/meson.build"; then
    sed -i "/^arm_common_ss = ss.source_set()/a arm_common_ss.add(when: 'CONFIG_M7332', if_true: files('m7332.c'))" \
        "$source/hw/arm/meson.build"
fi
printf '%s\n' 'CONFIG_M7332=y' > "$source/configs/devices/arm-softmmu/vidaa-m7332.mak"

mkdir -p "$build"
cd "$build"
if [ ! -f build.ninja ]; then
    "$source/configure" \
        --target-list=arm-softmmu --with-devices-arm=vidaa-m7332 \
        --without-default-features --without-default-devices \
        --enable-tcg --enable-fdt=system --enable-pixman \
        --disable-docs --disable-download
fi
ninja -j "${JOBS:-4}" qemu-system-arm
