#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION_FILE="${ROOT_DIR}/VERSION"
SPEC_FILE="${ROOT_DIR}/rpm/harbour-music-assistant.spec"
CMAKE_FILE="${ROOT_DIR}/CMakeLists.txt"

MODE="sync"
TARGET_RELEASE=""
CHANGELOG_MSG=""
UPDATE_CHANGELOG=1

usage() {
    cat <<'EOF'
Usage: scripts/sync-version.sh [options]

Reads the single source of truth in VERSION and propagates it across the
project (currently rpm/harbour-music-assistant.spec; CMake and C++ read
VERSION directly at configure time).

Options:
  --check              Verify all files are in sync with VERSION (no edits)
  --release <N>        Override RPM Release number (default: 1 on version change)
  --changelog <text>   Changelog bullet text when adding a %changelog entry
  --no-changelog       Do not prepend a %changelog entry when updating the spec
  -h, --help           Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --check)
            MODE="check"
            shift
            ;;
        --release)
            [[ $# -ge 2 ]] || { echo "Error: --release requires an argument" >&2; exit 1; }
            TARGET_RELEASE="$2"
            shift 2
            ;;
        --changelog)
            [[ $# -ge 2 ]] || { echo "Error: --changelog requires an argument" >&2; exit 1; }
            CHANGELOG_MSG="$2"
            shift 2
            ;;
        --no-changelog)
            UPDATE_CHANGELOG=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

if [[ ! -f "${VERSION_FILE}" ]]; then
    echo "Error: Missing ${VERSION_FILE}" >&2
    exit 1
fi

APP_VERSION="$(tr -d '[:space:]' < "${VERSION_FILE}")"
if [[ ! "${APP_VERSION}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Error: Invalid version '${APP_VERSION}' in VERSION (expected MAJOR.MINOR.PATCH)" >&2
    exit 1
fi

if [[ -n "${TARGET_RELEASE}" && ! "${TARGET_RELEASE}" =~ ^[0-9]+$ ]]; then
    echo "Error: Invalid --release '${TARGET_RELEASE}' (expected positive integer)" >&2
    exit 1
fi

if [[ ! -f "${SPEC_FILE}" ]]; then
    echo "Error: Missing ${SPEC_FILE}" >&2
    exit 1
fi

# Verify CMakeLists.txt reads VERSION rather than hardcoding a version literal.
if ! grep -q 'file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"' "${CMAKE_FILE}"; then
    echo "Error: ${CMAKE_FILE} does not read VERSION from repository root" >&2
    exit 1
fi

SPEC_VERSION="$(sed -n 's/^Version:[[:space:]]*\([^[:space:]]*\).*$/\1/p' "${SPEC_FILE}" | head -n 1)"
SPEC_RELEASE="$(sed -n 's/^Release:[[:space:]]*\([^[:space:]]*\).*$/\1/p' "${SPEC_FILE}" | head -n 1)"

if [[ -z "${SPEC_VERSION}" || -z "${SPEC_RELEASE}" ]]; then
    echo "Error: Could not parse Version/Release from ${SPEC_FILE}" >&2
    exit 1
fi

if [[ -z "${TARGET_RELEASE}" ]]; then
    if [[ "${SPEC_VERSION}" != "${APP_VERSION}" ]]; then
        TARGET_RELEASE="1"
    else
        TARGET_RELEASE="${SPEC_RELEASE}"
    fi
fi

# Parse top %changelog header version-release and author.
TOP_CHANGELOG_HEADER="$(awk '
    /^%changelog[[:space:]]*$/ { in_cl = 1; next }
    in_cl && /^\* / { print; exit }
' "${SPEC_FILE}")"

TOP_CHANGELOG_VR=""
EXISTING_PACKAGER=""
if [[ -n "${TOP_CHANGELOG_HEADER}" ]]; then
    TOP_CHANGELOG_VR="$(printf '%s\n' "${TOP_CHANGELOG_HEADER}" | sed -n 's/.* - \([^[:space:]]*\)[[:space:]]*$/\1/p')"
    EXISTING_PACKAGER="$(printf '%s\n' "${TOP_CHANGELOG_HEADER}" | sed -n 's/^\* [A-Za-z]\{3\} [A-Za-z]\{3\} [0-9 ]\{1,2\} [0-9]\{4\} \(.*\) - [^[:space:]]*[[:space:]]*$/\1/p')"
fi

EXPECTED_VR="${APP_VERSION}-${TARGET_RELEASE}"

if [[ "${MODE}" == "check" ]]; then
    errors=0
    if [[ "${SPEC_VERSION}" != "${APP_VERSION}" ]]; then
        echo "Out of sync: ${SPEC_FILE} Version is '${SPEC_VERSION}', expected '${APP_VERSION}'" >&2
        errors=1
    fi
    if [[ "${SPEC_RELEASE}" != "${TARGET_RELEASE}" ]]; then
        echo "Out of sync: ${SPEC_FILE} Release is '${SPEC_RELEASE}', expected '${TARGET_RELEASE}'" >&2
        errors=1
    fi
    if [[ "${UPDATE_CHANGELOG}" == "1" && "${TOP_CHANGELOG_VR}" != "${EXPECTED_VR}" ]]; then
        echo "Out of sync: ${SPEC_FILE} top %changelog entry is '${TOP_CHANGELOG_VR:-missing}', expected '${EXPECTED_VR}'" >&2
        errors=1
    fi
    if [[ ${errors} -ne 0 ]]; then
        echo "Run ./scripts/sync-version.sh to synchronize version files." >&2
        exit 1
    fi
    echo "Version check passed: ${APP_VERSION}-${TARGET_RELEASE}"
    exit 0
fi

# Determine packager for RPM %changelog (must stay ASCII/English date per rpmlint).
PACKAGER="${RPM_PACKAGER:-${EXISTING_PACKAGER}}"
if [[ -z "${PACKAGER}" ]]; then
    GIT_NAME="$(git -C "${ROOT_DIR}" config user.name 2>/dev/null || true)"
    GIT_EMAIL="$(git -C "${ROOT_DIR}" config user.email 2>/dev/null || true)"
    if [[ -n "${GIT_NAME}" && -n "${GIT_EMAIL}" ]]; then
        PACKAGER="${GIT_NAME} <${GIT_EMAIL}>"
    else
        PACKAGER="Release Maintainer <maintainer@localhost>"
    fi
fi

if [[ -z "${CHANGELOG_MSG}" ]]; then
    CHANGELOG_MSG="Release ${APP_VERSION}"
fi

NEED_CHANGELOG_INSERT=0
if [[ "${UPDATE_CHANGELOG}" == "1" && "${TOP_CHANGELOG_VR}" != "${EXPECTED_VR}" ]]; then
    NEED_CHANGELOG_INSERT=1
fi

if [[ "${SPEC_VERSION}" == "${APP_VERSION}" && "${SPEC_RELEASE}" == "${TARGET_RELEASE}" && "${NEED_CHANGELOG_INSERT}" == "0" ]]; then
    echo "Already in sync at ${APP_VERSION}-${TARGET_RELEASE}"
    exit 0
fi

RPM_DATE="$(LC_TIME=C date "+%a %b %d %Y")"
TMP_SPEC="$(mktemp)"
trap 'rm -f "${TMP_SPEC}"' EXIT

awk -v ver="${APP_VERSION}" \
    -v rel="${TARGET_RELEASE}" \
    -v insert_cl="${NEED_CHANGELOG_INSERT}" \
    -v rpm_date="${RPM_DATE}" \
    -v packager="${PACKAGER}" \
    -v cl_msg="${CHANGELOG_MSG}" '
BEGIN {
    inserted = 0
}
/^Version:[[:space:]]*/ {
    printf "Version:    %s\n", ver
    next
}
/^Release:[[:space:]]*/ {
    printf "Release:    %s\n", rel
    next
}
/^%changelog[[:space:]]*$/ {
    print
    if (insert_cl == 1 && inserted == 0) {
        printf "* %s %s - %s-%s\n", rpm_date, packager, ver, rel
        printf "- %s\n\n", cl_msg
        inserted = 1
    }
    next
}
{ print }
' "${SPEC_FILE}" > "${TMP_SPEC}"

mv "${TMP_SPEC}" "${SPEC_FILE}"
echo "Synchronized version ${APP_VERSION}-${TARGET_RELEASE} -> ${SPEC_FILE}"
