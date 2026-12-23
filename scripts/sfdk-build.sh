#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

"${ROOT_DIR}/scripts/sync-version.sh" --check

SIGN_PACKAGES="${SIGN_PACKAGES:-0}"
RUN_TESTS="${RUN_TESTS:-1}"
TEST_ONLY="${TEST_ONLY:-0}"
TARGETS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --sign)
            SIGN_PACKAGES=1
            shift
            ;;
        --no-tests)
            RUN_TESTS=0
            shift
            ;;
        --test-only)
            TEST_ONLY=1
            RUN_TESTS=1
            shift
            ;;
        *)
            TARGETS+=("$1")
            shift
            ;;
    esac
done

detect_sfdk() {
    if [[ -n "${SFDK_BIN:-}" && -x "${SFDK_BIN}" ]]; then
        echo "${SFDK_BIN}"
        return 0
    fi
    if command -v sfdk >/dev/null 2>&1; then
        command -v sfdk
        return 0
    fi
    local candidates=(
        "${HOME}/SailfishOS/bin/sfdk"
        "${HOME}/Applications/SailfishOS/bin/sfdk"
    )
    for c in "${candidates[@]}"; do
        if [[ -x "$c" ]]; then
            echo "$c"
            return 0
        fi
    done
    echo "Error: Could not find sfdk binary. Set SFDK_BIN=/path/to/sfdk" >&2
    return 1
}

SFDK="$(detect_sfdk)"

if [[ "${SIGN_PACKAGES}" == "1" ]]; then
    if ! "${SFDK}" config --show | grep -q "package.signing.user"; then
        echo "Error: --sign requested but sfdk 'package.signing.user' is not configured." >&2
        echo "Run: sfdk config --global --push package.signing.user <gpg-key-id>" >&2
        exit 1
    fi
fi

if [[ ${#TARGETS[@]} -eq 0 ]]; then
    if [[ -z "${SFOS_VERSION:-}" ]]; then
        # Prefer the oldest installed Sailfish OS release target for maximum
        # forward ABI compatibility across SFOS 4.x / 5.x devices.
        SFOS_VERSION="$(
            "${SFDK}" tools list 2>/dev/null \
                | sed -n 's/.*SailfishOS-\([0-9][0-9.]*\)-.*/\1/p' \
                | sort -V \
                | head -n 1
        )"
    fi
    if [[ -z "${SFOS_VERSION}" ]]; then
        echo "Error: Could not detect installed Sailfish OS SDK targets via 'sfdk tools list'." >&2
        exit 1
    fi
    TARGETS=(
        "SailfishOS-${SFOS_VERSION}-aarch64"
        "SailfishOS-${SFOS_VERSION}-armv7hl"
        "SailfishOS-${SFOS_VERSION}-i486"
    )
fi

if [[ "${RUN_TESTS}" == "1" ]]; then
    TEST_TARGET=""
    for t in "${TARGETS[@]}"; do
        if [[ "${t}" == *-i486 ]]; then
            TEST_TARGET="${t}"
            break
        fi
    done
    if [[ -z "${TEST_TARGET}" && -n "${SFOS_VERSION:-}" ]]; then
        TEST_TARGET="SailfishOS-${SFOS_VERSION}-i486"
    fi
    if [[ -n "${TEST_TARGET}" ]]; then
        TEST_DIR="${ROOT_DIR}/build/test-i486"
        echo "=== Running unit tests (${TEST_TARGET}) in ${TEST_DIR} ==="
        rm -rf "${TEST_DIR}"
        mkdir -p "${TEST_DIR}"
        (
            cd "${ROOT_DIR}"
            "${SFDK}" -c "target=${TEST_TARGET}" build-shell \
                bash -c "cmake -S '${ROOT_DIR}' -B '${TEST_DIR}' -DBUILD_TESTING=ON && cmake --build '${TEST_DIR}' -j\"\$(nproc)\" && ctest --test-dir '${TEST_DIR}' --output-on-failure"
        )
    fi
fi

if [[ "${TEST_ONLY}" == "1" ]]; then
    exit 0
fi

# Purge stale top-level RPMS directory if present.
rm -rf "${ROOT_DIR}/RPMS"

for target in "${TARGETS[@]}"; do
    arch="${target##*-}"
    bdir="${ROOT_DIR}/build/${arch}"
    echo "=== Building ${target} in ${bdir} ==="
    rm -rf "${bdir}"
    mkdir -p "${bdir}"
    (
        cd "${bdir}"
        BUILD_ARGS=()
        if [[ "${SIGN_PACKAGES}" == "1" ]]; then
            BUILD_ARGS+=("--sign")
        fi
        "${SFDK}" -c no-fix-version -c "target=${target}" build "${BUILD_ARGS[@]}" "${ROOT_DIR}"

        set +e
        CHECK_OUT="$("${SFDK}" -c "target=${target}" check -s harbour,rpmlint,rpmspec 2>&1)"
        CHECK_RC=$?
        set -e
        echo "${CHECK_OUT}"
        if [[ ${CHECK_RC} -ne 0 ]] || echo "${CHECK_OUT}" | grep -qE "[1-9][0-9]* errors?,|[1-9][0-9]* warnings?"; then
            echo "Error: sfdk check reported errors or warnings for ${target}" >&2
            exit 1
        fi

        if [[ "${SIGN_PACKAGES}" == "1" ]]; then
            for rpm_file in "${bdir}"/RPMS/*.rpm; do
                rpm -K "${rpm_file}"
            done
        fi
    )
done
