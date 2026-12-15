#!/bin/sh
# 配る zip（install.bat・DLL 2 つ・QuickLook のプラグイン・README.txt・LICENSES.txt）を作る。動作確認用の exe は入れない
#   sh pack.sh [出力先=.]
set -e
cd "$(dirname "$0")"
OUT=$(cd "${1:-.}" && pwd)
VER=$(tr -d '\r' < dist/install.bat | sed -n 's/^set "VER=\(.*\)"$/\1/p' | head -1)
python3 - "$OUT/tvpthumb-$VER.zip" "tvpthumb-$VER" "$VER" <<'PY'
import re, sys, zipfile
out, top, ver = sys.argv[1:4]
# 版がそろっているか（install.bat・プラグインの csproj と Metadata）
for f in ['quicklook/QuickLook.Plugin.TvppViewer.csproj', 'quicklook/QuickLook.Plugin.Metadata.config']:
    v = re.search(r'<Version>([^<]+)</Version>', open(f, encoding='utf-8').read()).group(1)
    if v != ver:
        sys.exit(f'{f} の版 {v} が install.bat の {ver} と違う')
# QuickLook のプラグイン（.qlplugin は zip。QuickLook で開いて Install）
ql = 'dist/QuickLook.Plugin.TvppViewer.qlplugin'
with zipfile.ZipFile(ql, 'w', zipfile.ZIP_DEFLATED) as z:
    z.write('quicklook/QuickLook.Plugin.Metadata.config', 'QuickLook.Plugin.Metadata.config')
    for f in ['QuickLook.Plugin.TvppViewer.dll', 'tvpthumb_x64.dll', 'LICENSES.txt']:
        z.write('dist/' + f, f)
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for f in ['install.bat', 'tvpthumb_x64.dll', 'tvpthumb_x86.dll', 'QuickLook.Plugin.TvppViewer.qlplugin', 'README.txt', 'LICENSES.txt']:
        z.write('dist/' + f, top + '/' + f)
print(out)
PY
