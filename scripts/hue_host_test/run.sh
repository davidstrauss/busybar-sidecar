#!/usr/bin/env bash
# Host test for lib/lan_http (the LAN HTTP(S) client behind the Hue and WiiM
# code), lib/hue's event stream parser and lib/wiim's client: builds them with the firmware's mbedTLS config
# (targets/f21/mbedtls/mbedtls_cfg.h), the same mbedTLS and Mongoose sources,
# and Furi stand-ins, then runs it against local fake devices
# (hue_test_server.py).
#
# Needs a host C compiler (CC, default "cc"; "python -m ziglang cc" works) and a
# Python with the 'cryptography' package (PYTHON, default "python3").
#
# Usage: scripts/hue_host_test/run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
CC="${CC:-cc}"
PYTHON="${PYTHON:-python3}"
WORK="$(mktemp -d)"
BASE_PORT="${BASE_PORT:-18443}"

cleanup() {
    if [[ -n "${SERVER_PID:-}" ]]; then
        kill "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT

"$PYTHON" "$HERE/hue_test_server.py" "$WORK" "$BASE_PORT" &
SERVER_PID=$!
for _ in $(seq 1 200); do
    [[ -f "$WORK/ready" ]] && break
    sleep 0.1
done
[[ -f "$WORK/ready" ]] || { echo "server did not start"; exit 1; }

MBEDTLS="$ROOT/lib/mbedtls/library"
MBEDTLS_SOURCES=(
    "$MBEDTLS"/bignum.c "$MBEDTLS"/bignum_core.c "$MBEDTLS"/md.c "$MBEDTLS"/md5.c
    "$MBEDTLS"/platform_util.c "$MBEDTLS"/ripemd160.c "$MBEDTLS"/des.c "$MBEDTLS"/dhm.c
    "$MBEDTLS"/ccm.c "$MBEDTLS"/gcm.c "$MBEDTLS"/oid.c "$MBEDTLS"/pem.c "$MBEDTLS"/base64.c
    "$MBEDTLS"/debug.c "$MBEDTLS"/error.c "$MBEDTLS"/constant_time.c
    "$MBEDTLS"/x509*.c "$MBEDTLS"/asn1*.c "$MBEDTLS"/ec*.c "$MBEDTLS"/rsa*.c
    "$MBEDTLS"/sha*.c "$MBEDTLS"/aes*.c "$MBEDTLS"/psa*.c "$MBEDTLS"/cipher*.c
    "$ROOT/lib/mbedtls_patch/ssl_tls13_generic.c" "$ROOT/lib/mbedtls_patch/pk_wrap.c"
)
for f in "$MBEDTLS"/pk*.c; do
    [[ "$(basename "$f")" == "pk_wrap.c" ]] || MBEDTLS_SOURCES+=("$f")
done
for f in "$MBEDTLS"/ssl*.c; do
    [[ "$(basename "$f")" == "ssl_tls13_generic.c" ]] || MBEDTLS_SOURCES+=("$f")
done

# shellcheck disable=SC2086
$CC -std=gnu11 -O1 -g -w \
    -I"$HERE/shim" \
    -I"$ROOT/lib/mbedtls_patch" -I"$ROOT/lib/mbedtls/include" -I"$MBEDTLS" \
    -I"$ROOT/targets/f21/mbedtls" \
    -I"$ROOT/lib/mongoose" -I"$ROOT/lib" -I"$ROOT/lib/lan_http" \
    '-DMBEDTLS_CONFIG_FILE="mbedtls_cfg.h"' \
    -DMG_ARCH=MG_ARCH_UNIX -DMG_TLS=MG_TLS_MBED -DMG_ENABLE_CUSTOM_RANDOM=1 -DMG_ENABLE_LOG=0 \
    -DMG_IO_SIZE=1460 -DMG_MAX_RECV_SIZE=262144 \
    "${MBEDTLS_SOURCES[@]}" \
    "$ROOT/lib/mongoose/mongoose.c" \
    "$ROOT/lib/fetch/fetch_chunked.c" \
    "$ROOT/lib/lan_http/lan_http.c" \
    "$ROOT/lib/wiim/wiim_client.c" "$ROOT/lib/wiim/wiim_presets.c" "$ROOT/lib/wiim/wiim_queue.c" \
    "$ROOT/lib/wiim/wiim_discovery.c" \
    "$ROOT/lib/hue/hue_events.c" \
    "$ROOT/lib/cjson/cJSON.c" \
    "$HERE/host_shim.c" \
    "$HERE/lan_http_host_test.c" \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
    -o "$WORK/lan_http_host_test"

"$WORK/lan_http_host_test" "$WORK" "$BASE_PORT"
