#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT_DIR="${ROOT_DIR}/scripts"
VERSION_FILE="${ROOT_DIR}/VERSION"
SPEC_FILE="${ROOT_DIR}/rpm/harbour-music-assistant.spec"

MESSAGE=""
COMMIT=1
TAG=1
ALLOW_DIRTY=0
DRY_RUN=0
BUMP_SPEC=""

usage() {
    local current="<missing>"
    if [[ -f "${VERSION_FILE}" ]]; then
        current="$(tr -d '[:space:]' < "${VERSION_FILE}")"
    fi
    cat <<EOF
Usage: scripts/bump-version.sh <major|minor|patch|X.Y.Z> [options]

Current version: ${current}

Bumps VERSION, propagates it through the project via scripts/sync-version.sh,
and creates a git commit and annotated tag (vX.Y.Z).

Arguments:
  major | minor | patch | X.Y.Z   Target version increment or explicit semver

Options:
  -m, --message <text>   Release note / RPM changelog summary (default: "Release <version>")
      --no-commit        Update files only; skip git commit and tag
      --no-tag           Create git commit without creating a git tag
      --allow-dirty      Allow running with unrelated uncommitted git changes
      --dry-run          Print planned changes without modifying files or git state
  -h, --help             Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -m|--message)
            [[ $# -ge 2 ]] || { echo "Error: $1 requires an argument" >&2; exit 1; }
            MESSAGE="$2"
            shift 2
            ;;
        --no-commit)
            COMMIT=0
            TAG=0
            shift
            ;;
        --no-tag)
            TAG=0
            shift
            ;;
        --allow-dirty)
            ALLOW_DIRTY=1
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Error: Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
        *)
            if [[ -n "${BUMP_SPEC}" ]]; then
                echo "Error: Unexpected argument '$1'" >&2
                usage >&2
                exit 1
            fi
            BUMP_SPEC="$1"
            shift
            ;;
    esac
done

if [[ -z "${BUMP_SPEC}" ]]; then
    usage >&2
    exit 1
fi

if [[ ! -f "${VERSION_FILE}" ]]; then
    echo "Error: Missing ${VERSION_FILE}" >&2
    exit 1
fi

CURRENT_VERSION="$(tr -d '[:space:]' < "${VERSION_FILE}")"
if [[ ! "${CURRENT_VERSION}" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]]; then
    echo "Error: Invalid current VERSION '${CURRENT_VERSION}' (expected MAJOR.MINOR.PATCH)" >&2
    exit 1
fi

MAJOR="${BASH_REMATCH[1]}"
MINOR="${BASH_REMATCH[2]}"
PATCH="${BASH_REMATCH[3]}"

case "${BUMP_SPEC}" in
    major)
        NEW_VERSION="$((MAJOR + 1)).0.0"
        ;;
    minor)
        NEW_VERSION="${MAJOR}.$((MINOR + 1)).0"
        ;;
    patch)
        NEW_VERSION="${MAJOR}.${MINOR}.$((PATCH + 1))"
        ;;
    *)
        if [[ ! "${BUMP_SPEC}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            echo "Error: Invalid bump target '${BUMP_SPEC}' (use major, minor, patch, or X.Y.Z)" >&2
            exit 1
        fi
        NEW_VERSION="${BUMP_SPEC}"
        ;;
esac

if [[ "${NEW_VERSION}" == "${CURRENT_VERSION}" ]]; then
    echo "Error: New version (${NEW_VERSION}) is identical to current version (${CURRENT_VERSION})" >&2
    exit 1
fi

TAG_NAME="v${NEW_VERSION}"
CHANGELOG_TEXT="${MESSAGE:-Release ${NEW_VERSION}}"

if [[ "${COMMIT}" == "1" ]]; then
    if ! git -C "${ROOT_DIR}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "Error: Not inside a git repository (use --no-commit to skip git)" >&2
        exit 1
    fi
    if [[ "${ALLOW_DIRTY}" == "0" ]] && [[ -n "$(git -C "${ROOT_DIR}" status --porcelain)" ]]; then
        echo "Error: Working tree has uncommitted changes. Commit/stash them or pass --allow-dirty." >&2
        exit 1
    fi
    if [[ "${TAG}" == "1" ]] && git -C "${ROOT_DIR}" rev-parse -q --verify "refs/tags/${TAG_NAME}" >/dev/null 2>&1; then
        echo "Error: Git tag '${TAG_NAME}' already exists" >&2
        exit 1
    fi
fi

if [[ "${DRY_RUN}" == "1" ]]; then
    echo "[dry-run] Current version: ${CURRENT_VERSION}"
    echo "[dry-run] New version:     ${NEW_VERSION}"
    echo "[dry-run] Files to update: VERSION, rpm/harbour-music-assistant.spec"
    echo "[dry-run] Changelog note:  ${CHANGELOG_TEXT}"
    if [[ "${COMMIT}" == "1" ]]; then
        echo "[dry-run] Git commit:      release: ${TAG_NAME}"
        if [[ "${TAG}" == "1" ]]; then
            echo "[dry-run] Git tag:         ${TAG_NAME}"
        fi
    fi
    exit 0
fi

printf '%s\n' "${NEW_VERSION}" > "${VERSION_FILE}"
"${SCRIPT_DIR}/sync-version.sh" --release 1 --changelog "${CHANGELOG_TEXT}"
"${SCRIPT_DIR}/sync-version.sh" --check

if [[ "${COMMIT}" == "1" ]]; then
    git -C "${ROOT_DIR}" add -- VERSION rpm/harbour-music-assistant.spec
    COMMIT_ARGS=(commit --only -m "release: ${TAG_NAME}")
    TAG_ARGS=(tag -a "${TAG_NAME}" -m "Release ${TAG_NAME}")
    if [[ -n "${MESSAGE}" ]]; then
        COMMIT_ARGS+=(-m "${MESSAGE}")
        TAG_ARGS+=(-m "${MESSAGE}")
    fi
    COMMIT_ARGS+=(-- VERSION rpm/harbour-music-assistant.spec)
    git -C "${ROOT_DIR}" "${COMMIT_ARGS[@]}"
    if [[ "${TAG}" == "1" ]]; then
        git -C "${ROOT_DIR}" "${TAG_ARGS[@]}"
    fi
    COMMIT_SHA="$(git -C "${ROOT_DIR}" rev-parse --short HEAD)"
    if [[ "${TAG}" == "1" ]]; then
        echo "Bumped version: ${CURRENT_VERSION} -> ${NEW_VERSION} (commit ${COMMIT_SHA}, tag ${TAG_NAME})"
        echo "Next: git push && git push origin ${TAG_NAME}"
    else
        echo "Bumped version: ${CURRENT_VERSION} -> ${NEW_VERSION} (commit ${COMMIT_SHA}, no tag)"
    fi
else
    echo "Bumped version: ${CURRENT_VERSION} -> ${NEW_VERSION} (no git commit)"
fi
