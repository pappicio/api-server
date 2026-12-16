#!/opt/bin/sh
# If an SBC (external Klipper host) answers, install/update the Mode Monitor on
# it over SSH. Asks user / port / password every time. Never fatal.
PLUGIN_DIR="${OC_PLUGIN_DIR:-$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)}"
PYTHON="/usr/data/python-hf/bin/python3"
H="$PLUGIN_DIR/scripts/sbc_install.py"

SBC_IP="$("$PYTHON" -I "$H" detect 2>/dev/null)" || {
    echo "[API Server] No SBC found: SoC-only installation."
    exit 0
}

# The oc-tunneled-mode-monitor plugin replaces the Mode Monitor bundled here. If the SBC already
# runs it (its dashboard answers /api/sbc-plugins), installing the old one would bring back the
# klipper-mode-monitor systemd service that the plugin removed: skip, no SSH, no questions.
# (By IP: python on the Creator cannot resolve .local names.)
if "$PYTHON" -I -c '
import sys, urllib.request
try:
    with urllib.request.urlopen("http://%s:8765/api/sbc-plugins" % sys.argv[1], timeout=5) as r:
        sys.exit(0 if r.status == 200 else 1)
except Exception:
    sys.exit(1)
' "$SBC_IP"; then
    echo "[API Server] SBC $SBC_IP runs the oc-tunneled-mode-monitor plugin: bundled Mode Monitor not installed."
    exit 0
fi
echo "[API Server] SBC found: $SBC_IP - installing Mode Monitor."

command -v ssh >/dev/null 2>&1 || { echo "[API Server] WARNING: ssh client missing, SBC not configured."; exit 1; }
[ -r /dev/tty ] || { echo "[API Server] WARNING: no terminal for SSH password, SBC not configured. Run: sh $0"; exit 1; }

printf "SBC SSH user [pi]: " >/dev/tty; read -r U </dev/tty; U="${U:-pi}"
printf "SBC SSH port [22]: " >/dev/tty; read -r P </dev/tty; P="${P:-22}"
case "$P" in ''|*[!0-9]*) echo "[API Server] WARNING: invalid port."; exit 1;; esac
case "$U" in ''|*[!A-Za-z0-9._-]*) echo "[API Server] WARNING: invalid user."; exit 1;; esac

# Same connection: if the plugin folder is there, stop before the bundled installer runs.
{
    echo 'if [ -d "$HOME/printer_data/plugins/oc-tunneled-mode-monitor" ]; then'
    echo '    echo "[API Server] SBC has the oc-tunneled-mode-monitor plugin: bundled Mode Monitor not installed."'
    echo '    exit 0'
    echo 'fi'
    "$PYTHON" -I "$H" payload
} | ssh -p "$P" "$U@$SBC_IP" bash -s ||
    { echo "[API Server] WARNING: SBC Mode Monitor installation failed."; exit 1; }
