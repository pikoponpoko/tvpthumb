#!/bin/sh
# 配る zip（install.bat・DLL 2 つ・README.txt・LICENSES.txt）を作る。動作確認用の exe は入れない
#   sh pack.sh [出力先=.]
set -e
cd "$(dirname "$0")"
OUT=$(cd "${1:-.}" && pwd)
VER=$(tr -d '\r' < dist/install.bat | sed -n 's/^set "VER=\(.*\)"$/\1/p' | head -1)
python3 - "$OUT/tvpthumb-$VER.zip" "tvpthumb-$VER" <<'PY'
import sys, zipfile
out, top = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for f in ['install.bat', 'tvpthumb_x64.dll', 'tvpthumb_x86.dll', 'README.txt', 'LICENSES.txt']:
        z.write('dist/' + f, top + '/' + f)
print(out)
PY
