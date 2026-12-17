#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BR_VERSION="${BR_VERSION:-2025.02.2}"
BR_DIR="${BR_DIR:-${ROOT_DIR}/buildroot-${BR_VERSION}}"
BR_EXT_DIR="${ROOT_DIR}/br2-external"
OUT_BASE="${ROOT_DIR}/out"
DIST_DIR="${ROOT_DIR}/dist"
DL_DIR="${ROOT_DIR}/dl"
CCACHE_DIR="${CCACHE_DIR:-${ROOT_DIR}/.ccache}"

export BR2_DL_DIR="${DL_DIR}"
export BR2_CCACHE_DIR="${CCACHE_DIR}"
export CCACHE_DIR="${CCACHE_DIR}"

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
  mkdir -p "${DL_DIR}"
  ARCHIVE="${DL_DIR}/buildroot-${BR_VERSION}.tar.xz"
  curl -fsSL "https://buildroot.org/downloads/buildroot-${BR_VERSION}.tar.xz" -o "${ARCHIVE}"
  tar -xf "${ARCHIVE}" -C "${ROOT_DIR}"
fi

mkdir -p "${OUT_BASE}" "${DIST_DIR}" "${DL_DIR}" "${CCACHE_DIR}"

# Show ccache stats before build
if command -v ccache >/dev/null 2>&1; then
  ccache -z || true
fi

for cfg in "${DEFCONFIGS[@]}"; do
  slug="${cfg#gallaui_}"
  slug="${slug%_defconfig}"
  out_dir="${OUT_BASE}/${slug}"
  cfg_path="${BR_EXT_DIR}/configs/${cfg}"
  hash_file="${out_dir}/.defconfig.sha256"
  mkdir -p "${out_dir}"

  if [[ "${CLEAN_MODE}" -eq 1 ]]; then
    echo "[${slug}] Clean build requested..."
    make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" clean
    rm -f "${hash_file}"
  fi

  # Only regenerate .config if missing or the defconfig actually changed.
  # Avoiding unnecessary defconfig re-runs preserves Buildroot stamps so
  # unchanged packages are NOT rebuilt.
  new_hash="$(sha256sum "${cfg_path}" | awk '{print $1}')"
  old_hash=""
  [[ -f "${hash_file}" ]] && old_hash="$(cat "${hash_file}")"

  if [[ ! -f "${out_dir}/.config" || "${new_hash}" != "${old_hash}" ]]; then
    echo "[${slug}] Configuring (${cfg})..."
    make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" "${cfg}"
    echo "${new_hash}" > "${hash_file}"
  else
    echo "[${slug}] Defconfig unchanged — incremental build (only changed items)."
  fi

  # Always run incremental make so overlay / post-image changes are picked up quickly
  make -C "${BR_DIR}" O="${out_dir}" BR2_EXTERNAL="${BR_EXT_DIR}" -j"$(nproc)"

  for img in "${out_dir}/images/"*.img; do
    [[ -f "${img}" ]] && cp -f "${img}" "${DIST_DIR}/"
  done
done

if command -v ccache >/dev/null 2>&1; then
  ccache -s || true
fi

echo "GallaUI build complete. Artifacts in: ${DIST_DIR}"
