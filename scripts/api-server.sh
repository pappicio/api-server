#!/opt/bin/sh
set -eu
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PLUGIN_DIR="$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)"
NATIVE="$PLUGIN_DIR/bin/api-server-native"
SCREEN=/usr/data/opencreator/bridge/cmd/oc-screen
[ -x "$NATIVE" ] || { echo "[API Server] Native binary missing: $NATIVE" >&2; exit 1; }
# Display Manager on the SBC: after a change of mode the touchscreen must read the other Moonraker. It goes on by itself, and ends.
[ ! -x "$SCREEN" ] || "$SCREEN" boot || true
exec "$NATIVE"
