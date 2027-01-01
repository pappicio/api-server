#!/opt/bin/sh
set -eu

echo "[API Server] Removing plugin integrations..."

PYTHON="/usr/data/python-hf/bin/python3"

"$PYTHON" <<'PY'
import os
import re
import json
import shutil
from datetime import datetime

macros_path = "/usr/data/opencreator/klipper/config/my-printer.cfg"
navi_path = "/usr/data/opencreator/klipper/config/.theme/navi.json"

def backup(path):
    if os.path.isfile(path):
        target = path + ".bak." + datetime.now().strftime("%Y%m%d-%H%M%S")
        shutil.copy2(path, target)
        print("[API Server] Backup:", target)

if os.path.isfile(macros_path):
    with open(macros_path) as f:
        content = f.read()

    updated = content
    patterns = [
        r"(?ms)^\[gcode_shell_command oc_tunneled_mode\][ \t]*\n.*?(?=^[\[#;]|\Z)",
        r"(?ms)^\[gcode_macro TUNNELED_MODE\][ \t]*\n.*?(?=^[\[#;]|\Z)",
        r"(?ms)\n?# BEGIN api-server\n.*?^# END api-server\n?",
    ]

    for pattern in patterns:
        updated = re.sub(pattern, "", updated)

    if updated != content:
        backup(macros_path)
        with open(macros_path, "w") as f:
            f.write(updated)
        print("[API Server] Removed managed Klipper sections.")
    else:
        print("[API Server] No managed Klipper sections found.")

if os.path.isfile(navi_path):
    with open(navi_path) as f:
        navigation = json.load(f)

    if not isinstance(navigation, list):
        raise SystemExit("ERROR: Navigation JSON must contain a list.")

    updated = [
        item for item in navigation
        if not (
            isinstance(item, dict)
            and item.get("title") == "Tunneled Mode"
            and str(item.get("href", "")).endswith(":8765/go_tunneled")
        )
    ]

    if len(updated) != len(navigation):
        with open(navi_path + ".tmp", "w") as f:
            json.dump(updated, f, indent=2)
            f.write("\n")
        os.chmod(navi_path + ".tmp", 0o644)
        os.replace(navi_path + ".tmp", navi_path)
        print("[API Server] Removed Tunneled Mode navigation entry.")

print("[API Server] Configuration preserved.")
PY

# Mainsail/Fluidd integration (re-added every 30 s by the running server, so after it stopped)
for d in /usr/data/mainsail /usr/data/fluidd; do
    [ -f "$d/index.html" ] && sed -i 's#<!-- opencreator-inject --><script src="opencreator-inject.js" defer></script>##' "$d/index.html"
    rm -f "$d/opencreator-inject.js"
done
# Pages that only this plugin could remove; the plugin on the SBC puts its own back when it is updated
[ ! -x /usr/data/opencreator/bridge/cmd/oc-happyscreen ] || /usr/data/opencreator/bridge/cmd/oc-happyscreen --remove-all || true
for n in ocpm-lines oc-wled-macros oc-notifier-macros oc-happyscreen oc-wg-route oc-screen oc-midi-play oc-midi-files oc-config; do rm -f "/usr/data/opencreator/bridge/cmd/$n"; done
sh "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/scripts/klipper-sections.sh" remove || true
echo "[API Server] Uninstallation completed."
echo "[API Server] Configuration preserved: /usr/data/opencreator/api-server.json"
