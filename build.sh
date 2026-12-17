#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BR_VERSION="${BR_VERSION:-2025.02.2}"
BR_DIR="${BR_DIR:-${ROOT_DIR}/buildroot-${BR_VERSION}}"
BR_EXT_DIR="${ROOT_DIR}/br2-external"
OUT_BASE="${ROOT_DIR}/out"
DIST_DIR="${ROOT_DIR}/dist"

usage() {
  echo "Usage: $0 [smartpro|brick|all] [--clean]"
  exit 1
}

TARGET="${1:-all}"
CLEAN_MODE=0
if [[ "${2:-}" == "--clean" || "${1:-}" == "--clean" ]]; then
  CLEAN_MODE=1
  [[ "${1:-}" == "--clean" ]] && TARGET="all"
fi

case "${TARGET}" in
  smartpro) DEFCONFIGS=("gallaui_trimui_smart_pro_defconfig") ;;
  brick)    DEFCONFIGS=("gallaui_trimui_brick_defconfig") ;;
  all)      DEFCONFIGS=("gallaui_trimui_smart_pro_defconfig" "gallaui_trimui_brick_defconfig") ;;
  *)        usage ;;
esac

if [[ ! -d "${BR_DIR}" ]]; then
  mkdir -p "${ROOT_DIR}/dl"
  ARCHIVE="${ROOT_DIR}/dl/buildroot-${BR_VERSION}.tar.xz"
  curl -fsSL "https://buildroot.org/downloads/buildroot-${BR_VERSION}.tar.xz" -o "${ARCHIVE}"
  tar -xf "${ARCHIVE}" -C "${ROOT_DIR}"
fi

mkdir -p "${OUT_BASE}" "${DIST_DIR}" "${ROOT_DIR}/.ccache"

for cfg in "${DEFCONFIGS[@]}"; do
  slug="${cfg#gallaui_}"
  slug="${slug%_defconfig}"
  out_dir="${OUT_BASE}/${slug}"
  mkdir -p "${out_dir}"

  if [[ "${CLEAN_MODE}" -eq 1 ]]; then
    make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" clean
  fi

  make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" "${cfg}"
  make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" -j"$(nproc)"

  for img in "${out_dir}/images/"*.img; do
    [[ -f "${img}" ]] && cp -f "${img}" "${DIST_DIR}/"
  done
done

echo "GallaUI build complete. Artifacts in: ${DIST_DIR}"
