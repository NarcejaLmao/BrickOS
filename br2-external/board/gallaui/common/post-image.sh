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

rm -rf "${BINARIES_DIR}/genimage.tmp"
genimage \
  --rootpath "${TARGET_DIR}" \
  --tmppath "${BINARIES_DIR}/genimage.tmp" \
  --inputpath "${BINARIES_DIR}" \
  --outputpath "${BINARIES_DIR}" \
  --config "${GENIMAGE_CFG}"
