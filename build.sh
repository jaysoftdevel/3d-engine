#!/usr/bin/env bash
set -euo pipefail
project_root=$(cd -- "$(dirname -- "$0")" && pwd -P)
if ! command -v python3 >/dev/null 2>&1; then
    printf 'Missing build requirement: Python 3.10 or newer.\n' >&2
    exit 1
fi
exec python3 -B "$project_root/tools/build_project.py" --root "$project_root" --no-install --project jsd.engine --expected 0.5.108 -- "$@"
