#!/bin/sh
# Add the two small, stock model-configuration inputs missing from the assembled
# UI root. Usage: prepare-model-config.sh ROOTFS EMMC_IMAGE
set -eu

tree=${1:?usage: prepare-model-config.sh ROOTFS EMMC_IMAGE}
image=${2:?usage: prepare-model-config.sh ROOTFS EMMC_IMAGE}

# AppApi_GetModelInfo reads this exact path (MODEL_INFO_PATH in
# libAppIpcCommon.so), which is the root file on p41, not p26's
# /config/appipc/ModelInfo.ini. Preserve the stock file metadata with cp -a.
if [ "${APPS:-0}" != 1 ]; then
    lo=$(losetup -f --show -o $((4497667 * 512)) \
        --sizelimit $((1228800 * 512)) "$image")
    m=$(mktemp -d /root/m7332-modelinfo.XXXXXX)
    mount -o ro "$lo" "$m"
    mkdir -p "$tree/APPS"
    cp -a "$m/ModelInfo.ini" "$tree/APPS/ModelInfo.ini"
    umount "$m"
    losetup -d "$lo"
    rmdir "$m"
fi

# AppApi_GetPlatformProjectID loads /cusdata/config/project_id.ini and uses
# model:gProjectID. Always source it from p33, the stock /hidata/critical
# partition, rather than trusting any stale copy in the extracted rootfs.
# p33's critical.ini has ProjectId = 9 (43A60GEVS_0010, Czech Republic).
lo=$(losetup -f --show -o $((1544451 * 512)) \
    --sizelimit $((16384 * 512)) "$image")
m=$(mktemp -d /root/m7332-critical.XXXXXX)
mount -o ro "$lo" "$m"
mkdir -p "$tree/hidata/critical/config"
cp -a "$m/config/critical.ini" "$tree/hidata/critical/config/critical.ini"
umount "$m"
losetup -d "$lo"
rmdir "$m"
project_id_source=$tree/hidata/critical/config/critical.ini

project_id=$(awk -F= '/^[[:space:]]*ProjectId[[:space:]]*=/ {
    gsub(/[[:space:]]/, "", $2); print $2; exit
}' "$project_id_source")
[ -n "$project_id" ] || {
    echo "missing ProjectId in $project_id_source" >&2
    exit 1
}
mkdir -p "$tree/cusdata/config"
printf '[model]\ngProjectID = %s\n' "$project_id" \
    >"$tree/cusdata/config/project_id.ini"
chmod 644 "$tree/cusdata/config/project_id.ini"
echo "VIDAA model config: p33 ProjectId=$project_id -> /cusdata/config/project_id.ini"
