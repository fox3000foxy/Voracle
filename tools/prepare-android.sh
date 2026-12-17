#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "$#" -ne 1 ]; then
  echo "Usage: $0 /path/to/exported-native-weights" >&2
  exit 1
fi
python3 tools/beatrice/deduplicate_native.py "$1" android/app/src/main/assets/beatrice-native
