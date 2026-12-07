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
echo "[API Server] SBC found: $SBC_IP - installing Mode Monitor."

command -v ssh >/dev/null 2>&1 || { echo "[API Server] WARNING: ssh client missing, SBC not configured."; exit 1; }
[ -r /dev/tty ] || { echo "[API Server] WARNING: no terminal for SSH password, SBC not configured. Run: sh $0"; exit 1; }

printf "SBC SSH user [pi]: " >/dev/tty; read -r U </dev/tty; U="${U:-pi}"
printf "SBC SSH port [22]: " >/dev/tty; read -r P </dev/tty; P="${P:-22}"
case "$P" in ''|*[!0-9]*) echo "[API Server] WARNING: invalid port."; exit 1;; esac
case "$U" in ''|*[!A-Za-z0-9._-]*) echo "[API Server] WARNING: invalid user."; exit 1;; esac

"$PYTHON" -I "$H" payload | ssh -p "$P" "$U@$SBC_IP" bash -s ||
    { echo "[API Server] WARNING: SBC Mode Monitor installation failed."; exit 1; }
echo "[API Server] SBC Mode Monitor installed."
