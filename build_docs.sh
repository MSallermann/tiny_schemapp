#!/usr/bin/env bash
# Build, serve, and reload the documentation while editing.
set -euo pipefail

repo_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$repo_dir"

docs_python=python
if [[ -x build/docs-venv/bin/python ]]; then
    docs_python="$repo_dir/build/docs-venv/bin/python"
fi

if ! "$docs_python" -m sphinx_autobuild --version >/dev/null 2>&1; then
    printf 'Install the documentation dependencies first:\n  "%s" -m pip install -r "%s/docs/requirements.txt"\n' \
        "$docs_python" "$repo_dir" >&2
    exit 1
fi

exec "$docs_python" -m sphinx_autobuild \
    -b html -W \
    --host 127.0.0.1 --port 8000 --open-browser \
    --watch include/tiny_schema++ --watch examples --watch python \
    -d build/docs/doctrees \
    "$@" docs build/docs/html
