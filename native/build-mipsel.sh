#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TC_DIR=${TC_DIR:-/home/ubuntu/ingenic-toolchain/mips-xburst2-linux-toolchain-r6.0.0/bin}
CC=${CC:-$TC_DIR/mips-xburst2-linux-gnu-gcc}
READELF=${READELF:-$TC_DIR/mips-xburst2-linux-gnu-readelf}
FILE=${FILE:-file}
OUTPUT="$ROOT/build/api-server-native-mipsel"
[ -x "$CC" ] || { echo "Missing Creator 5 compiler: $CC" >&2; exit 1; }
[ -x "$READELF" ] || { echo "Missing target readelf: $READELF" >&2; exit 1; }
command -v "$FILE" >/dev/null 2>&1 || { echo "Missing file utility" >&2; exit 1; }
mkdir -p "$ROOT/build"
"$CC" -Os -Wall -Wextra -Wno-format-truncation -std=c99 \
    -mabi=32 -march=mips32r2 -EL -mnan=2008 -pthread \
    "$ROOT/src/main.c" "$ROOT/src/routes.c" "$ROOT/src/config.c" \
    "$ROOT/src/moonraker.c" "$ROOT/src/sync.c" "$ROOT/src/dashboard.c" \
    "$ROOT/src/plugins.c" "$ROOT/src/jobs.c" "$ROOT/src/inject.c" "$ROOT/src/bridge.c" \
    "$ROOT/src/commands.c" "$ROOT/src/auth.c" "$ROOT/src/setup.c" "$ROOT/src/machine.c" \
    "$ROOT/src/happypage.c" "$ROOT/src/happyscreen.c" "$ROOT/src/names.c" "$ROOT/src/json.c" "$ROOT/src/util.c" -o "$OUTPUT" -lcrypt -lm
"$FILE" "$OUTPUT"
    HEADER=$("$READELF" -h "$OUTPUT")
    printf '%s\n' "$HEADER" | grep -q 'Class:.*ELF32'
    printf '%s\n' "$HEADER" | grep -qi 'Data:.*little endian'
    printf '%s\n' "$HEADER" | grep -qi 'Machine:.*MIPS'
    printf '%s\n' "$HEADER" | grep -qi 'o32'
    printf '%s\n' "$HEADER" | grep -qi 'mips32r2'
    PROGRAMS=$("$READELF" -l "$OUTPUT")
    printf '%s\n' "$PROGRAMS" | grep -q '/lib/ld-linux-mipsn8.so.1'
echo "Built Creator 5 native backend: $OUTPUT"
# only now, after every check above passed: the binary the plugin runs
BIN="$ROOT/../bin/api-server-native"
mkdir -p "$ROOT/../bin"
cp "$OUTPUT" "$BIN"
chmod 755 "$BIN"
echo "Installed: $(cd "$ROOT/../bin" && pwd)/api-server-native"
