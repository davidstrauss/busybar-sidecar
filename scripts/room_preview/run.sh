#!/usr/bin/env bash
# Renders sample frames of the room screen (applications/main/room) to PNG,
# enlarged so the pixels can be judged: <out_dir>/<frame>_front.png and
# _back.png. Needs a host C compiler (CC, default "cc") and python3.
#
# Usage: scripts/room_preview/run.sh [out_dir]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="${1:-$ROOT/dist/room_preview}"
CC="${CC:-cc}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$OUT"
$CC -std=gnu11 -O1 -Wall -Wextra -Wno-missing-field-initializers \
    -I"$HERE/shim" -I"$ROOT/applications/main/room" -I"$ROOT/lib" \
    "$ROOT/applications/main/room/room_draw.c" "$HERE/preview.c" \
    -o "$WORK/preview"
"$WORK/preview" "$WORK"
python3 -I "$HERE/to_png.py" "$WORK" "$OUT"
