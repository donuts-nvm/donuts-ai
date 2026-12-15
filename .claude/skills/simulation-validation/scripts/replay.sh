#!/usr/bin/env bash
# Replay determinístico de um trace SIFT (mesmo trace + mesma config = mesmas estatísticas).
#   replay.sh OUTDIR [args do run-sniper...]
#   ex.: replay.sh /tmp/x/base -c gainestown
#        replay.sh /tmp/x/nvm  -c gainestown -c donuts/nvm --build-dir=build/x86-sde-debug
# Variáveis: TRACE (padrão: FFT 1 núcleo, gravado uma vez em .refs/traces/fft.sift), NCORES (padrão 1).
set -euo pipefail
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
OUT=${1:?uso: replay.sh OUTDIR [args do run-sniper]}; shift
TRACE=${TRACE:-$ROOT/.refs/traces/fft.sift}
if [ ! -f "$TRACE" ]; then
  mkdir -p "$(dirname "$TRACE")"
  make -s -C "$ROOT/test/fft" fft
  "$ROOT/record-trace" -o "${TRACE%.sift}" --roi -- "$ROOT/test/fft/fft" -p 1 > "${TRACE%.sift}.record.log" 2>&1
fi
"$ROOT/run-sniper" -d "$OUT" -n "${NCORES:-1}" "$@" --traces="$TRACE" > "$OUT.log" 2>&1 \
  || { echo "FALHOU: veja $OUT.log"; tail -20 "$OUT.log"; exit 1; }
grep -E 'Elapsed time' "$OUT.log" | tail -1
