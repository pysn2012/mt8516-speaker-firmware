#!/usr/bin/env bash
# Build the static ARM64 userland daemons (ledd, keyd, logfilter) into
# deploy/data-opt/ for push to a DingDong mini2 (MT8516, aarch64).
#
# Requirements:
#   sudo apt-get install gcc-aarch64-linux-gnu
#
# Usage:
#   tools/daemons/build.sh
#   CC=aarch64-linux-gnu-gcc tools/daemons/build.sh
set -euo pipefail

cd "$(dirname "$0")/../.."
CC="${CC:-aarch64-linux-gnu-gcc}"
OUT="deploy/data-opt"
mkdir -p "$OUT"

for name in ledd keyd logfilter; do
    "$CC" -static -Os -s -Wall "tools/daemons/$name.c" -o "$OUT/$name"
done

ls -l "$OUT/ledd" "$OUT/keyd" "$OUT/logfilter"
file "$OUT/ledd" "$OUT/keyd" "$OUT/logfilter" 2>/dev/null || true
