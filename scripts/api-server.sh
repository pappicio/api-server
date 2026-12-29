#!/opt/bin/sh
set -eu
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PLUGIN_DIR="$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)"
NATIVE="$PLUGIN_DIR/bin/api-server-native"
[ -x "$NATIVE" ] || { echo "[API Server] Native binary missing: $NATIVE" >&2; exit 1; }
sh "$SCRIPT_DIR/ram-boost.sh" off || true
exec "$NATIVE"
