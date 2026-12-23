#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export PYTHONDONTWRITEBYTECODE=1

if [[ "${1:-}" == "--setup" ]]; then
    shift
    "${ROOT_DIR}/scripts/sfdk-debug.sh" setup
    "${ROOT_DIR}/scripts/sfdk-ui.sh" setup
fi

exec python3 -B -m unittest discover -s "${ROOT_DIR}/tests/ui" -p "test_*.py" -v "$@"
