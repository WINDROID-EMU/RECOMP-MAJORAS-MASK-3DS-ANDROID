#!/usr/bin/env bash
# ---------------------------------------------------------------
# emit-shaders.sh — Pré-compila shaders PICA200 offline e envia
# para o aparelho Android via adb, evitando travamento em runtime.
#
# Uso:
#   ./tools/emit-shaders.sh <title_id_hex> [build_dir]
#
# Exemplo (MM3D / Project Restoration):
#   ./tools/emit-shaders.sh 0004000000125600 build-mm3d
#
# O que faz:
#   1. Reconstrói o jogo (garante que --emit-shaders está linkado)
#   2. Roda --emit-shaders para compilar pipelines.bin + vsprograms.bin
#      para SPIR-V em <build_dir>/shaders/shadercache/spv/
#   3. Faz adb push dos .spv para <app_data>/shadercache/spv/ do aparelho
# ---------------------------------------------------------------
set -uo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

TID="${1:-}"
BUILD_DIR="${2:-build-mm3d}"

if [[ -z "$TID" ]]; then
  echo "Uso: $0 <title_id_hex> [build_dir]"
  echo "  Exemplo: $0 0004000000125600 build-mm3d"
  exit 1
fi

PIPELINES="$ROOT_DIR/games/$TID/pipelines.bin"
VSPROGRAMS="$ROOT_DIR/games/$TID/vsprograms.bin"

if [[ ! -f "$PIPELINES" ]]; then
  echo "ERRO: pipelines.bin não encontrado: $PIPELINES"
  exit 1
fi

echo "==> Rebuildando o jogo ($BUILD_DIR)..."
ninja -C "$BUILD_DIR" 2>&1 | tail -3

EMIT_DIR="$ROOT_DIR/$BUILD_DIR/shaders"
echo "==> Pré-compilando shaders offline em $EMIT_DIR ..."
rm -rf "$EMIT_DIR"
"$ROOT_DIR/$BUILD_DIR/mm3d" --emit-shaders "$EMIT_DIR" "$PIPELINES" \
  ${VSPROGRAMS:+$VSPROGRAMS} 2>&1 | tail -5

APP_PKG="org.recomp3ds.mm3d"
APP_DATA="/data/data/$APP_PKG/files"
REMOTE_SPV="$APP_DATA/shadercache/spv"

echo "==> Enviando .spv para o aparelho ($REMOTE_SPV) ..."
# Garante que o diretório existe no aparelho
adb shell "run-as $APP_PKG sh -c 'mkdir -p $REMOTE_SPV'" </dev/null 2>&1 | tail -2

# adb push não escreve diretamente em /data/data/: push para /data/local/tmp
# e copia com run-as (roda como o app, que tem permissão no próprio data dir).
N=0
while IFS= read -r -d '' f; do
  bn="$(basename "$f")"
  adb push "$f" "/data/local/tmp/$bn" </dev/null >/dev/null 2>&1 || true
  adb shell "run-as $APP_PKG sh -c 'cp /data/local/tmp/$bn $REMOTE_SPV/$bn'" </dev/null >/dev/null 2>&1 || true
  adb shell "rm -f /data/local/tmp/$bn" </dev/null >/dev/null 2>&1 || true
  N=$((N + 1))
done < <(find "$EMIT_DIR/shadercache/spv" -name '*.spv' -print0 2>/dev/null)

echo "==> Concluído: $N shaders pré-compilados enviados para o aparelho."
echo "    Agora inicie o jogo normalmente — ele encontrará os spv em cache"
echo "    e não precisará compilar shaders durante o gameplay."
