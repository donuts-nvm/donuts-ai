#!/usr/bin/env bash
# Clona ou atualiza os repositórios de referência em .refs/ (gitignored).
# Uso: sync_refs.sh [--all]   (--all inclui os históricos grandes: snipersim_bk2 ~1,1 GB e benchmarks-old com LFS)
set -u
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
DEST="${DONUTS_REFS:-$ROOT/.refs}"
mkdir -p "$DEST"
export GIT_TERMINAL_PROMPT=0 GIT_LFS_SKIP_SMUDGE=1   # pinballs em LFS não são baixados
REPOS=(
  snipersim/snipersim snipersim/benchmarks
  donuts-nvm/donuts donuts-nvm/donuts-old donuts-nvm/donuts-hybrid donuts-nvm/benchmarks
  kleberkruger/donuts_7.4 kleberkruger/snipersim kleberkruger/snipersim_bk3
  kleberkruger/PiCL kleberkruger/NVOverlay kleberkruger/tese-doutorado
)
[ "${1:-}" = "--all" ] && REPOS+=(kleberkruger/snipersim_bk2 donuts-nvm/benchmarks-old)
for r in "${REPOS[@]}"; do
  d="$DEST/${r/\//__}"
  if [ -d "$d/.git" ]; then
    git -C "$d" fetch -q --all --prune && git -C "$d" merge -q --ff-only 2>/dev/null
    echo "atualizado  $r  $(git -C "$d" log -1 --format='%h %ad' --date=short)"
  else
    git clone -q --filter=blob:limit=5m "https://github.com/$r" "$d" \
      && echo "clonado     $r  $(git -C "$d" log -1 --format='%h %ad' --date=short)" \
      || echo "FALHOU      $r"
  fi
done
