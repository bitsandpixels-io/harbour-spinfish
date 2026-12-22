#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

detect_sfdk() {
    if [[ -n "${SFDK_BIN:-}" && -x "${SFDK_BIN}" ]]; then
        echo "${SFDK_BIN}"
        return 0
    fi
    local candidates=(
        "/home/lukasz/Applications/SailfishOS/bin/sfdk"
        "/home/ltuz/Applications/SailfishOS/bin/sfdk"
    )
    for c in "${candidates[@]}"; do
        if [[ -x "$c" ]]; then
            echo "$c"
            return 0
        fi
    done
    if command -v sfdk >/dev/null 2>&1; then
        command -v sfdk
        return 0
    fi
    echo "Error: Could not find sfdk binary. Set SFDK_BIN=/path/to/sfdk" >&2
    return 1
}

SFDK="$(detect_sfdk)"
TARGETS=("$@")
if [[ ${#TARGETS[@]} -eq 0 ]]; then
    if [[ -z "${SFOS_VERSION:-}" ]]; then
        if "${SFDK}" tools list 2>/dev/null | grep -q "SailfishOS-5.2.0.23-aarch64"; then
            SFOS_VERSION="5.2.0.23"
        else
            SFOS_VERSION="5.1.0.11"
        fi
    fi
    TARGETS=(
        "SailfishOS-${SFOS_VERSION}-aarch64"
        "SailfishOS-${SFOS_VERSION}-armv7hl"
        "SailfishOS-${SFOS_VERSION}-i486"
    )
fi

for target in "${TARGETS[@]}"; do
    arch="${target##*-}"
    bdir="${ROOT_DIR}/build/${arch}"
    echo "=== Building ${target} in ${bdir} ==="
    rm -rf "${bdir}"
    mkdir -p "${bdir}"
    (
        cd "${bdir}"
        "${SFDK}" -c "target=${target}" build "${ROOT_DIR}"
        "${SFDK}" -c "target=${target}" check -s harbour,rpmlint,rpmspec
    )
done
