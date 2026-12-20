#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
DATA_DIR="$ROOT_DIR/data/mm3d"
PIPELINES_BIN="$ROOT_DIR/games/0004000000125600/pipelines.bin"
REMOTE_DIR="/sdcard/Android/data/org.recomp3ds.mm3d/files/game"

if ! command -v adb >/dev/null 2>&1; then
    echo "Error: adb is not installed or not in PATH." >&2
    exit 1
fi

DEVICE_COUNT="$(adb devices | awk 'NR > 1 && $2 == "device" { count++ } END { print count + 0 }')"
if [ "$DEVICE_COUNT" -eq 0 ]; then
    echo "Error: no Android device attached in 'device' state." >&2
    adb devices >&2
    exit 1
fi

REQUIRED_FILES=("exheader.bin" "code.bin" "info.json" "romfs.bin")
MISSING=0
for file in "${REQUIRED_FILES[@]}"; do
    if [ ! -f "$DATA_DIR/$file" ]; then
        echo "Error: missing required file: $DATA_DIR/$file" >&2
        MISSING=1
    fi
done
if [ "$MISSING" -ne 0 ]; then
    exit 1
fi

echo "Creating remote directory: $REMOTE_DIR"
adb shell mkdir -p "$REMOTE_DIR"

echo "Pushing $DATA_DIR/. -> $REMOTE_DIR/"
adb push "$DATA_DIR/." "$REMOTE_DIR/"

if [ -f "$PIPELINES_BIN" ]; then
    echo "Pushing $PIPELINES_BIN -> $REMOTE_DIR/pipelines.bin"
    adb push "$PIPELINES_BIN" "$REMOTE_DIR/pipelines.bin"
fi

echo "Remote files in $REMOTE_DIR:"
adb shell ls -lh "$REMOTE_DIR"
