#!/opt/bin/sh
set -eu
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PLUGIN_DIR="$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)"
NATIVE="$PLUGIN_DIR/bin/api-server-native"
SCREEN=/usr/data/opencreator/bridge/cmd/oc-screen
# OpenCreator's own copying of the settings brings the folder mode-monitor of the SBC here too, where nothing uses it. Back in
# tunneled mode it would put old files over the new ones there. Mode Monitor does the same with the folder api-server.
OTHER="${OC_KLIPPER_CONFIG:-/usr/data/opencreator/klipper/config}/mode-monitor"
if [ -d "$OTHER" ] && [ ! -L "$OTHER" ]; then rm -f "$OTHER"/*.cfg; rmdir "$OTHER" 2>/dev/null || true; fi
[ -x "$NATIVE" ] || { echo "[API Server] Native binary missing: $NATIVE" >&2; exit 1; }
# Display Manager on the SBC: after a change of mode the touchscreen must read the other Moonraker. It goes on by itself, and ends.
[ ! -x "$SCREEN" ] || "$SCREEN" boot || true
# the links of the plugins in the Mainsail menu follow the address of this printer: when the network is up
( for _ in 1 2 3 4 5 6 7 8 9 10 11 12; do
      ip -4 route get 192.0.2.1 >/dev/null 2>&1 && break; sleep 10
  done
  /usr/data/python-hf/bin/python3 -I "$SCRIPT_DIR/oc_navi.py" refresh ) </dev/null 2>&1 &
# some routers lose an answer when the IPv4 and the IPv6 of a site are asked together ("Could not resolve host"): one at a time,
# here and in what the buttons Install and Update start
export RES_OPTIONS="${RES_OPTIONS:-single-request-reopen timeout:2 attempts:5}"
exec "$NATIVE"
