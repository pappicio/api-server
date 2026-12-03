
#!/opt/bin/sh
set -eu

PLUGIN_DIR="${OC_PLUGIN_DIR:-$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)}"
SCRIPTS_DIR="/usr/data/opencreator/scripts"
CONFIG="/usr/data/opencreator/api-server.json"
MACROS="/usr/data/opencreator/klipper/config/oc-macros.cfg"
PYTHON="/usr/data/python-hf/bin/python3"

UPDATE_MODE=0
[ "${1:-}" = "--update" ] && UPDATE_MODE=1

echo "[API Server] Installing native plugin..."

[ -f "$PLUGIN_DIR/scripts/api_server.py" ] || {
    echo "[API Server] ERROR: api_server.py not found."
    exit 1
}

[ -f "$PLUGIN_DIR/scripts/api-server.sh" ] || {
    echo "[API Server] ERROR: api-server.sh not found."
    exit 1
}

[ -f "$MACROS" ] || {
    echo "[API Server] ERROR: oc-macros.cfg not found."
    exit 1
}

# Remove the previous Script Runner-managed copy.
if [ -f "$SCRIPTS_DIR/api_server.py" ]; then
    rm -f "$SCRIPTS_DIR/api_server.py"
    echo "[API Server] Removed legacy shared script."
fi

SYNC_VALUE="$("$PYTHON" -c '
import json, sys
try:
    with open(sys.argv[1]) as f:
        value = json.load(f).get("sync_firmware_res", None)
        print("" if value is None else str(value).lower())
except Exception:
    print("")
' "$CONFIG")"

# The External Host is discovered at runtime through mDNS.

if [ "$UPDATE_MODE" -eq 0 ] && [ -z "$SYNC_VALUE" ]; then
    if ( : </dev/tty ) 2>/dev/null; then
        printf "[API Server] Synchronize calibrations on SoC/Tunneled switches? (y/N): " > /dev/tty
        read -r SYNC_CHOICE < /dev/tty || SYNC_CHOICE=""

        case "$SYNC_CHOICE" in
            y|Y|yes|YES|Yes) SYNC_VALUE=true ;;
            *) SYNC_VALUE=false ;;
        esac
    else
        SYNC_VALUE=false
    fi
fi

SYNC_VALUE="$SYNC_VALUE" \
CONFIG="$CONFIG" \
MACROS="$MACROS" \
"$PYTHON" <<'PY'
import os
import json
import re
import shutil
from datetime import datetime

config_path = os.environ["CONFIG"]
macros_path = os.environ["MACROS"]

sync_value = os.environ.get("SYNC_VALUE", "").strip().lower()

def backup(path):
    if os.path.isfile(path):
        suffix = datetime.now().strftime("%Y%m%d-%H%M%S")
        target = path + ".bak." + suffix
        shutil.copy2(path, target)
        print("[API Server] Backup:", target)

try:
    with open(config_path) as f:
        config = json.load(f)
except FileNotFoundError:
    config = {}

if not isinstance(config, dict):
    raise SystemExit("[API Server] ERROR: API config must be a JSON object.")

changed = False

if sync_value in ("true", "false") and "sync_firmware_res" not in config:
    config["sync_firmware_res"] = sync_value == "true"
    changed = True

if changed or not os.path.exists(config_path):
    os.makedirs(os.path.dirname(config_path), exist_ok=True)
    backup(config_path)
    with open(config_path, "w") as f:
        json.dump(config, f, indent=4)
        f.write("\n")

print("[API Server] Configuration preserved and updated.")

# Add only missing Klipper sections.
with open(macros_path) as f:
    macros = f.read()

sections = [
    (
        "gcode_shell_command oc_tunneled_mode",
        """[gcode_shell_command oc_tunneled_mode]
command: curl -fsS --max-time 10 "http://127.0.0.1:8765/go_tunneled" >/dev/null
timeout: 15.
verbose: False"""
    ),
    (
        "gcode_macro TUNNELED_MODE",
        """[gcode_macro TUNNELED_MODE]
description: Switch Creator 5 to Tunneled mode
gcode:
    RUN_SHELL_COMMAND CMD=oc_tunneled_mode"""
    )
]

missing = []
for section, content in sections:
    pattern = r"(?m)^\[" + re.escape(section) + r"\]\s*$"
    if not re.search(pattern, macros):
        missing.append(content)

if missing:
    backup(macros_path)
    with open(macros_path, "a") as f:
        f.write("\n\n# BEGIN api-server\n")
        f.write("\n\n".join(missing))
        f.write("\n# END api-server\n")
    print("[API Server] Klipper macro integration updated.")
else:
    print("[API Server] Klipper macros already present.")

# Mainsail navigation is verified by api_server.py at process startup.

PY

echo "[API Server] Installation completed successfully."

# Restart API Server after installation or update.
sh "$PLUGIN_DIR/restart.sh"
