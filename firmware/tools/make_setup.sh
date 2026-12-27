#!/bin/bash
# usage: tools/make_setup.sh SETUP_PASSWORD   (8+ characters, same as SETUP_PASS in src/secrets.h)
set -euo pipefail
cd "$(dirname "$0")/.."; [ ${#1} -ge 8 ]; t=$(mktemp)
uv run -q --with segno python - "$1" > "$t" <<'PY'
import segno,json,sys
print(json.dumps([[list(map(int,r)) for r in segno.make(t,error='m',micro=False).matrix] for t in (f'WIFI:T:WPA;S:Fridge-Setup;P:{sys.argv[1]};;','http://192.168.4.1')]))
PY
node tools/setup.mjs "$t" "$1" src/setup.bin; rm "$t"
