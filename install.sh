
#!/opt/bin/sh
set -eu

OC_PEER_OUT="$(mktemp 2>/dev/null || echo "/tmp/oc-peer.$$")"; OC_PEER_KEEP=1; export OC_PEER_OUT OC_PEER_KEEP    # its answers, for the SBC steps below
# Other side (SoC / SBC), mDNS, API Server and Mode Monitor: asks, and installs only what is missing. Never fatal.
sh "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/scripts/oc-peer.sh" soc "${1:-}" || true

# opencreator-mdns provides opencreatorsoc.local / opencreatorsbc.local.
# New install: required. Update of an installed plugin: only a warning.
PLUGINS_DIR="$(dirname -- "${OC_PLUGIN_DIR:-/usr/data/opencreator/plugins/this}")"
if [ ! -f "$PLUGINS_DIR/opencreator-mdns/opencreator-plugin.json" ]; then
    if [ "${1:-}" = "--update" ]; then
        echo "WARNING: opencreator-mdns is not installed. Install it with:"
        echo "  oc-plugin install https://github.com/pappicio/opencreator-mdns"
    else
        echo "ERROR: opencreator-mdns is required. Install it first, then retry:"
        echo "  oc-plugin install https://github.com/pappicio/opencreator-mdns"
        exit 1
    fi
fi

# oc-wireguard before 0.6.4 wrote the IP in its own manifest: git saw a local change, and "oc-plugin update" stopped
# there, before the plugins that follow. This plugin is updated first: put that file back.
WG="$PLUGINS_DIR/oc-wireguard"
if [ -d "$WG/.git" ] && ! git -C "$WG" diff --quiet -- opencreator-plugin.json 2>/dev/null; then
    git -C "$WG" checkout -q -- opencreator-plugin.json 2>/dev/null && echo "[API Server] oc-wireguard: update unblocked." || true
fi

PLUGIN_DIR="${OC_PLUGIN_DIR:-$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)}"
SCRIPTS_DIR="/usr/data/opencreator/scripts"
CONFIG="/usr/data/opencreator/api-server.json"
KLIPPER_CONFIG="/usr/data/opencreator/klipper/config"
MACROS="$KLIPPER_CONFIG/my-printer.cfg"
PRINTER_CFG="$KLIPPER_CONFIG/printer.cfg"
OLD_MACROS="$KLIPPER_CONFIG/oc-macros.cfg"
NAVI="$KLIPPER_CONFIG/.theme/navi.json"
PYTHON="/usr/data/python-hf/bin/python3"

UPDATE_MODE=0
[ "${1:-}" = "--update" ] && UPDATE_MODE=1

echo "[API Server] Installing native C plugin..."

[ -x "$PLUGIN_DIR/bin/api-server-native" ] || {
    echo "[API Server] ERROR: native MIPS binary not found. Build it on Ubuntu with native/build-mipsel.sh first."
    exit 1
}

[ -f "$PLUGIN_DIR/scripts/api-server.sh" ] || {
    echo "[API Server] ERROR: api-server.sh not found."
    exit 1
}

[ -f "$PRINTER_CFG" ] || {
    echo "[API Server] ERROR: printer.cfg not found: $PRINTER_CFG"
    exit 1
}

# Klipper sections for the plugins of the SBC, in klipper/config/api-server/ (config/api-server.cfg loads that folder)
sh "$PLUGIN_DIR/scripts/klipper-sections.sh" install || echo "[API Server] WARNING: Klipper sections not written."

# What the versions before have left: the Klipper config in this folder, and the small plugin that showed the fan of the SBC
rm -rf "$PLUGIN_DIR/config/plugins"
rm -f "$PLUGIN_DIR/config/oc_sbc_notifier.cfg"
OLD_SENSOR="$PLUGINS_DIR/oc-opi-fan-sensor"
if [ -f "$OLD_SENSOR/opencreator-plugin.json" ]; then
    OCP=$(command -v oc-plugin 2>/dev/null || echo /usr/data/opencreator/plugin-manager/oc-plugin)
    if sh "$OCP" remove oc-opi-fan-sensor --no-restart >/dev/null 2>&1 </dev/null; then
        echo "[API Server] oc-opi-fan-sensor removed: the API Server does its work now."
    else
        echo "[API Server] WARNING: oc-opi-fan-sensor not removed. By hand: oc-plugin remove oc-opi-fan-sensor"
    fi
fi

# Remove the previous Script Runner-managed copy.
if [ -f "$SCRIPTS_DIR/api_server.py" ]; then
    rm -f "$SCRIPTS_DIR/api_server.py"
    echo "[API Server] Removed legacy shared script."
fi

# Read existing configuration without changing it.
REMOTE_HOST="$("$PYTHON" -c '
import json, sys
try:
    with open(sys.argv[1]) as f:
        print(json.load(f).get("remote_host", ""))
except Exception:
    print("")
' "$CONFIG")"

SYNC_VALUE="$("$PYTHON" -c '
import json, sys
try:
    with open(sys.argv[1]) as f:
        value = json.load(f).get("sync_firmware_res", None)
        print("" if value is None else str(value).lower())
except Exception:
    print("")
' "$CONFIG")"

# An SBC that answers is used as Remote Host without asking.
if [ -z "$REMOTE_HOST" ] && "$PYTHON" -I "$PLUGIN_DIR/scripts/sbc_install.py" detect >/dev/null 2>&1; then
    REMOTE_HOST="$("$PYTHON" -I "$PLUGIN_DIR/scripts/sbc_install.py" name)"
    echo "[API Server] SBC detected: $REMOTE_HOST"
fi

# Installed from another plugin, here or on the SBC: the SBC address comes from there ("none": no SBC).
[ -n "$REMOTE_HOST" ] || REMOTE_HOST="${OC_API_REMOTE_HOST:-}"
[ -n "$REMOTE_HOST" ] || REMOTE_HOST="$(sed -n 's/^HOST=//p' "$OC_PEER_OUT" 2>/dev/null || true)"
[ -n "$REMOTE_HOST" ] || ! grep -q '^PEER=no' "$OC_PEER_OUT" 2>/dev/null || REMOTE_HOST=none

# Ask for initial settings only during a fresh interactive installation.
if [ "$UPDATE_MODE" -eq 0 ] && [ -z "$REMOTE_HOST" ]; then
    if ( : </dev/tty ) 2>/dev/null; then
        printf "[API Server] Remote Host name or IPv4 (e.g. opencreatorsbc.local; leave empty for local-only mode): " > /dev/tty
        read -r REMOTE_HOST < /dev/tty || REMOTE_HOST=""
    else
        echo "[API Server] No terminal available. Continuing in local-only mode."
    fi
fi

[ "$REMOTE_HOST" != none ] || REMOTE_HOST=""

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

# Determine the Creator 5 address using the selected network route.
CREATOR_HOST=""

if [ -n "$REMOTE_HOST" ]; then
    CREATOR_HOST="$(ip -4 route get "$REMOTE_HOST" 2>/dev/null |
        sed -n 's/.* src \([^ ]*\).*/\1/p' | head -n 1)"
fi

if [ -z "$CREATOR_HOST" ]; then
    CREATOR_HOST="$(ip -4 route get 1.1.1.1 2>/dev/null |
        sed -n 's/.* src \([^ ]*\).*/\1/p' | head -n 1)"
fi

# Links use the mDNS name when this printer publishes it.
if /opt/bin/avahi-resolve-host-name -4 opencreatorsoc.local 2>/dev/null |
    grep -q "opencreatorsoc"; then
    CREATOR_HOST="opencreatorsoc.local"
fi

REMOTE_HOST="$REMOTE_HOST" \
CREATOR_HOST="$CREATOR_HOST" \
SYNC_VALUE="$SYNC_VALUE" \
CONFIG="$CONFIG" \
MACROS="$MACROS" \
PRINTER_CFG="$PRINTER_CFG" \
OLD_MACROS="$OLD_MACROS" \
NAVI="$NAVI" \
"$PYTHON" <<'PY'
import os
import json
import ipaddress
import re
import shutil
from datetime import datetime

config_path = os.environ["CONFIG"]
macros_path = os.environ["MACROS"]
printer_cfg = os.environ["PRINTER_CFG"]
old_macros_path = os.environ["OLD_MACROS"]
navi_path = os.environ["NAVI"]

remote = os.environ.get("REMOTE_HOST", "").strip()
creator = os.environ.get("CREATOR_HOST", "").strip()
sync_value = os.environ.get("SYNC_VALUE", "").strip().lower()

def valid_host(value):
    """IPv4 address or host name."""
    if re.fullmatch(r"[0-9.]+", value):
        try:
            return str(ipaddress.IPv4Address(value))
        except ValueError:
            return None
    if re.fullmatch(r"[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*", value):
        return value
    return None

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

if remote:
    remote = valid_host(remote)
    if not remote:
        raise SystemExit("[API Server] ERROR: Invalid Remote Host name or address.")

    if config.get("remote_host") != remote:
        config["remote_host"] = remote
        changed = True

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

BLOCK_RE = r"(?ms)\n?# BEGIN api-server\n.*?^# END api-server\n?"

# Legacy: oc-macros.cfg no longer exists; drop our block if one is left over,
# otherwise Klipper would see the same sections twice.
if os.path.isfile(old_macros_path):
    with open(old_macros_path) as f:
        old = f.read()
    cleaned, count = re.subn(BLOCK_RE, "\n", old)
    if count:
        backup(old_macros_path)
        with open(old_macros_path, "w") as f:
            f.write(cleaned)
        print("[API Server] Removed legacy block from oc-macros.cfg.")
        old = cleaned

    # oc-macros.cfg is obsolete: when nothing else is left in it, delete it and
    # drop every [include oc-macros.cfg]. If another plugin still keeps macros
    # there, leave file and includes alone so those macros keep loading.
    if old.strip():
        print("[API Server] WARNING: oc-macros.cfg still has other macros; left in place.")
    else:
        include_re = re.compile(
            r"(?im)^[ \t]*\[include[ \t]+oc-macros\.cfg[ \t]*\][ \t]*(?:[#;].*)?(?:\r?\n|$)")
        for folder, _dirs, names in os.walk(os.path.dirname(old_macros_path)):
            for name in names:
                if not name.endswith(".cfg") or name == "oc-macros.cfg":
                    continue
                path = os.path.join(folder, name)
                try:
                    with open(path) as f:
                        text = f.read()
                except (OSError, UnicodeDecodeError):
                    continue
                stripped, n = include_re.subn("", text)
                if n:
                    backup(path)
                    with open(path, "w") as f:
                        f.write(stripped)
                    print("[API Server] Removed [include oc-macros.cfg] from %s." % path)
        os.remove(old_macros_path)
        print("[API Server] Deleted obsolete oc-macros.cfg.")

# Macros live in my-printer.cfg (created when missing).
if os.path.isfile(macros_path):
    with open(macros_path) as f:
        macros = f.read()
else:
    macros = ""
    open(macros_path, "w").close()
    print("[API Server] Created my-printer.cfg.")

# printer.cfg must include my-printer.cfg: add it before SAVE_CONFIG (or at the end).
with open(printer_cfg) as f:
    plines = f.readlines()
inc_re = re.compile(r"^\s*\[include\s+my-printer\.cfg\]\s*(?:[#;].*)?$")
if not any(inc_re.match(l.rstrip("\r\n")) for l in plines):
    backup(printer_cfg)
    idx = next((i for i, l in enumerate(plines) if "SAVE_CONFIG" in l), None)
    if idx is None:
        if plines and plines[-1].strip():
            plines.append("\n")
        plines.append("[include my-printer.cfg]\n")
    else:
        plines.insert(idx, "[include my-printer.cfg]\n\n")
    with open(printer_cfg, "w") as f:
        f.writelines(plines)
    print("[API Server] Added [include my-printer.cfg] to printer.cfg.")

sections = [
    (
        "gcode_shell_command oc_tunneled_mode",
        """[gcode_shell_command oc_tunneled_mode]
command: curl -sS --max-time 10 -X POST "http://127.0.0.1:8765/api/mode/tunneled"
timeout: 15.
verbose: True"""
    ),
    (
        "gcode_macro TUNNELED_MODE",
        """[gcode_macro TUNNELED_MODE]
description: Switch Creator 5 to Tunneled mode
gcode:
    RUN_SHELL_COMMAND CMD=oc_tunneled_mode"""
    )
]

updated_macros = macros
for section, content in sections:
    pattern = r"(?ms)^\[" + re.escape(section) + r"\][ \t]*\n.*?(?=^[\[#;]|\Z)"    # an unindented comment belongs to what follows
    match = re.search(pattern, updated_macros)
    if match:
        replacement = content.rstrip() + "\n\n"
        updated_macros = updated_macros[:match.start()] + replacement + updated_macros[match.end():]
    else:
        if updated_macros and not updated_macros.endswith("\n"):
            updated_macros += "\n"
        updated_macros += "\n" + content.rstrip() + "\n"

if updated_macros != macros:
    backup(macros_path)
    with open(macros_path, "w") as f:
        f.write(updated_macros)
    print("[API Server] Klipper mode macro integration updated.")
else:
    print("[API Server] Klipper mode macro integration already current.")

# Configure Mainsail navigation when the Creator IP is available.
if creator:
    creator = valid_host(creator)
    if not creator:
        raise SystemExit("[API Server] ERROR: Invalid Creator name or address.")

    try:
        with open(navi_path) as f:
            navigation = json.load(f)
    except FileNotFoundError:
        navigation = []

    if not isinstance(navigation, list):
        raise SystemExit("[API Server] ERROR: Navigation JSON must contain a list.")

    entry = {
        "title": "Tunneled Mode",
        "href": "http://%s:8765/go_tunneled" % creator,
        "target": "_self",
        "icon": "M21,9L17,5V8H10V10H17V13M7,11L3,15L7,19V16H14V14H7V11Z",
        "position": 90
    }

    matches = [
        i for i, item in enumerate(navigation)
        if isinstance(item, dict) and item.get("title") == "Tunneled Mode"
    ]

    if matches:
        first = matches[0]
        updated = dict(navigation[first])
        updated.update(entry)
        navigation[first] = updated

        for index in reversed(matches[1:]):
            del navigation[index]
    else:
        navigation.append(entry)

    os.makedirs(os.path.dirname(navi_path), exist_ok=True)
    backup(navi_path)

    with open(navi_path, "w") as f:
        json.dump(navigation, f, indent=2)
        f.write("\n")

    print("[API Server] Mainsail navigation configured.")
else:
    print("[API Server] Creator IP unavailable. Navigation was not changed.")
PY

echo "[API Server] Installation completed successfully."

# Mainsail injection is read by the web server (not root): keep it readable
# even when the plugin was copied with restrictive permissions.
if [ -f "$PLUGIN_DIR/integration/opencreator-inject.js" ]; then
    chmod 755 "$PLUGIN_DIR" "$PLUGIN_DIR/integration"
    chmod 644 "$PLUGIN_DIR/integration/opencreator-inject.js"
fi

# mDNS on the Creator: opencreator-mdns plugin, if missing. OC_MDNS_NO_PEER=1: its own SBC step
# (another SSH, another password) is not needed, the SBC step below covers the SBC side. Never fatal.
MDNS_URL="https://github.com/pappicio/opencreator-mdns.git"
OCP=$(command -v oc-plugin 2>/dev/null || echo /usr/data/opencreator/plugin-manager/oc-plugin)
if [ -d /usr/data/opencreator/plugins/opencreator-mdns ]; then
    echo "[API Server] opencreator-mdns already installed."
elif [ -x "$OCP" ]; then
    echo "[API Server] Installing opencreator-mdns (mDNS names opencreatorsoc.local / opencreatorsbc.local)..."
    OC_MDNS_NO_PEER=1 "$OCP" install "$MDNS_URL" ||
        echo "[API Server] WARNING: opencreator-mdns not installed (it needs Entware). The API Server works without it."
else
    echo "[API Server] WARNING: oc-plugin not found, opencreator-mdns not installed."
fi

# Mode Monitor on the SBC: updated too. Not when it was just installed, when there is no SBC, or when
# another plugin is installing the API Server (OC_NO_PEER=1).
if [ "${OC_NO_PEER:-}" != 1 ] && ! grep -Eq '^(PEER=no|SSH=1)' "$OC_PEER_OUT" 2>/dev/null; then
    OC_CREATOR_HOST="$CREATOR_HOST" OC_PLUGIN_DIR="$PLUGIN_DIR" \
        sh "$PLUGIN_DIR/scripts/install_sbc.sh" ||
        echo "[API Server] WARNING: SBC not configured (SoC install is complete)."
fi
# OpenCreator's link between the printer and the SBC (oc-plugin link): asks once, tunneled mode only. Never fatal.
sh "$PLUGIN_DIR/scripts/oc-link.sh" || true
rm -f "$OC_PEER_OUT"

# Commands of the bridge that come with this plugin: copies, because the bridge refuses links.
BRIDGE_CMD="/usr/data/opencreator/bridge/cmd"
mkdir -p "$BRIDGE_CMD"
for f in "$PLUGIN_DIR"/bridge/*; do
    n="$(basename "$f")"
    cp "$f" "$BRIDGE_CMD/.$n.new" && chmod 755 "$BRIDGE_CMD/.$n.new" && mv -f "$BRIDGE_CMD/.$n.new" "$BRIDGE_CMD/$n" ||
        echo "[API Server] WARNING: bridge command $n not installed."
done
# The pages it has put on the touchscreen for the plugins of the SBC: brought up to date, never added here.
"$BRIDGE_CMD/oc-happyscreen" --refresh || echo "[API Server] WARNING: touchscreen pages not updated."

# Restart API Server after installation or update.
sh "$PLUGIN_DIR/restart.sh"
