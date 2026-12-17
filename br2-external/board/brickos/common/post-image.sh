#!/usr/bin/env bash
set -euo pipefail

# Buildroot passes BINARIES_DIR as $1; skip it so getopts sees -c
shift

GENIMAGE_CFG=""
while getopts ":c:" opt; do
  case "${opt}" in
    c) GENIMAGE_CFG="${OPTARG}" ;;
  esac
done

# p3: read-only userland (squashfs)
[[ -x "${BINARIES_DIR}/userland/bin/brickos-ui" ]] || { echo "ERROR: launcher missing from userland" >&2; exit 1; }
rm -f "${BINARIES_DIR}/userland.squashfs" "${BINARIES_DIR}/data.ext4"
mksquashfs "${BINARIES_DIR}/userland" "${BINARIES_DIR}/userland.squashfs" -noappend -all-root -comp gzip

# p4: writable data (ext4), mounted at /mnt/ROMS
DATA_DIR="${BINARIES_DIR}/data.tmp"
rm -rf "${DATA_DIR}"
mkdir -p "${DATA_DIR}/roms" "${DATA_DIR}/artwork" "${DATA_DIR}/brickos/config" "${DATA_DIR}/brickos/covers"
mkfs.ext4 -q -F -L BRICKOS_DATA -E root_owner=0:0 -d "${DATA_DIR}" "${BINARIES_DIR}/data.ext4" 512M

rm -rf "${BINARIES_DIR}/genimage.tmp"
genimage \
  --rootpath "${TARGET_DIR}" \
  --tmppath "${BINARIES_DIR}/genimage.tmp" \
  --inputpath "${BINARIES_DIR}" \
  --outputpath "${BINARIES_DIR}" \
  --config "${GENIMAGE_CFG}"
