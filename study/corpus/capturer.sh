#!/bin/bash
# Fabrique le corpus : capturer.sh dossier_sortie (root, node+playwright, python3+pandas, accès npm)
set -e; ici=$(cd "$(dirname "$0")" && pwd); mkdir -p "$1"; cd "$1"; cp "$ici"/*.js "$ici"/pd.py .
[ -d node_modules/typescript ] || { npm init -y >/dev/null; npm i --silent typescript@5 three lodash echarts react-dom @faker-js/faker; }
node gen.js; node br.js & node ts.js & T=$!; python3 pd.py & P=$!; sleep 17
C="python3 $ici/../capture.py"
$C chromium.bin 500 $(pgrep -f 'type=renderer') $(pgrep -f 'type=gpu') & $C node.bin 200 $T & $C python.bin 200 $P & wait
cat chromium.bin node.bin python.bin > corpus.bin; ls -la *.bin
