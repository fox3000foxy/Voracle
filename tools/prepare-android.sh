#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "$#" -ne 1 ]; then
  echo "Usage: $0 /path/to/exported-native-weights" >&2
  exit 1
fi
python3 tools/beatrice/deduplicate_native.py "$1" android/app/src/main/assets/beatrice-native
python3 - <<'PYTHON'
import hashlib,json
from pathlib import Path
p=Path('android/app/src/main/assets/beatrice-native')
(p/'manifest.json').write_text(json.dumps({f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in p.glob('*.weights')},sort_keys=True))
PYTHON
