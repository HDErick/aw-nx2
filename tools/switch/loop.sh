#!/usr/bin/env bash
# The Switch port's loop, one command a layer (docs/switch-dev-loop.md):
#   tools/switch/loop.sh pc|emu|hw <scenario> [options]      tools/switch/loop.sh list
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
for python in python3 python py; do
    if command -v "$python" > /dev/null 2>&1 && "$python" -c 'import sys; sys.exit(sys.version_info < (3, 10))' 2> /dev/null; then
        exec "$python" "$here/loop.py" "$@"
    fi
done
echo "loop.sh needs Python 3.10 or later" >&2
exit 1
