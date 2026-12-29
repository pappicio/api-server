#!/opt/bin/sh
# If an SBC (external Klipper host) answers and something is missing or too old there, set it up over SSH
# (sbc-bootstrap.sh). The Mode Monitor of the SBC says what is installed: no answer, SSH. Never fatal.
PLUGIN_DIR="${OC_PLUGIN_DIR:-$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)}"
PYTHON="/usr/data/python-hf/bin/python3"
H="$PLUGIN_DIR/scripts/sbc_install.py"

SBC_IP="$("$PYTHON" -I "$H" detect 2>/dev/null)" || {
    echo "[API Server] No SBC found: SoC-only installation."
    exit 0
}

echo "[API Server] SBC found: $SBC_IP - checking the Mode Monitor plugin there."

# The Mode Monitor may be starting again right now, for example because it is being updated at the same time: when it does not
# answer, half a minute of patience before the password is asked. A clear "no" (not linked, a print...) does not wait.
S="$PLUGIN_DIR/scripts/oc_setup.py"
LINKED=0; WHY=""; N=0
while :; do
    if "$PYTHON" -I "$H" current "$SBC_IP" 2>/dev/null; then
        echo "[API Server] SBC: everything is there and up to date, no SSH needed."
        exit 0
    fi
    if WHY="$("$PYTHON" -I "$S" check "$SBC_IP" 2>&1)"; then LINKED=1; break; fi
    case "$WHY" in *"urlopen error"*|*"timed out"*|*"reset"*|*"closed connection"*|*"HTTP Error 50"*|*"another installation"*) ;; *) break ;; esac
    N=$((N + 1)); [ "$N" -le "${OC_SBC_TRIES:-15}" ] || break
    [ "$N" != 1 ] || echo "[API Server] The Mode Monitor of the SBC does not answer now (is it being updated?): waiting for it..."
    sleep 2
done

# Linked (oc-plugin link): the Mode Monitor there updates itself when asked, in both modes, without SSH
if [ "$LINKED" = 1 ]; then
    for id in oc-tunneled-mdns oc-tunneled-mode-monitor; do "$PYTHON" -I "$S" install "$id" || true; done
    for _ in 1 2 3 4 5 6 7 8; do            # it is starting again
        sleep 2
        if "$PYTHON" -I "$H" current "$SBC_IP" 2>/dev/null; then
            echo "[API Server] SBC: up to date, no SSH needed."
            exit 0
        fi
    done
fi

# An older Mode Monitor: OpenCreator's link updates it, in tunneled mode
OCP=/usr/data/opencreator/plugin-manager/oc-plugin
if sh "$OCP" --on sbc list 2>/dev/null | grep -q "^oc-tunneled-mode-monitor "; then
    echo "[API Server] Updating the Mode Monitor through the link with the SBC..."
    sh "$OCP" --on sbc update oc-tunneled-mode-monitor || true
    for _ in 1 2 3 4 5 6 7 8; do            # it is starting again
        sleep 2
        if "$PYTHON" -I "$H" current "$SBC_IP" 2>/dev/null; then
            echo "[API Server] SBC: up to date, no SSH needed."
            exit 0
        fi
    done
    echo "[API Server] Not enough: going on with SSH."
fi

command -v ssh >/dev/null 2>&1 || { echo "[API Server] WARNING: ssh client missing, SBC not configured."; exit 1; }
[ -r /dev/tty ] || { echo "[API Server] WARNING: no terminal for SSH password, SBC not configured. Run: sh $0"; exit 1; }

[ -z "$WHY" ] || printf '%s\n' "[API Server] The SBC has to be updated over SSH ($(printf '%s' "$WHY" | tail -n 1))" >/dev/tty
printf "SBC SSH user [pi]: " >/dev/tty; read -r U </dev/tty; U="${U:-pi}"
printf "SBC SSH port [22]: " >/dev/tty; read -r P </dev/tty; P="${P:-22}"
case "$P" in ''|*[!0-9]*) echo "[API Server] WARNING: invalid port."; exit 1;; esac
case "$U" in ''|*[!A-Za-z0-9._-]*) echo "[API Server] WARNING: invalid user."; exit 1;; esac

# One SSH session with a terminal (sudo may ask the password): the bootstrap removes old leftovers,
# installs/updates oc-plugin, then installs/updates oc-tunneled-mdns and oc-tunneled-mode-monitor.
B64="$("$PYTHON" -I -c 'import base64,sys;print(base64.b64encode(open(sys.argv[1],"rb").read()).decode())' "$PLUGIN_DIR/scripts/sbc-bootstrap.sh")"
CH="${OC_CREATOR_HOST:-}"
case "$CH" in *[!A-Za-z0-9.-]*) CH="";; esac
SSH_KEEP=""; CTL="/tmp/.oc-ssh-$(id -u)"        # the connection that oc-peer.sh left open, if any
if ssh -V 2>&1 | grep -q OpenSSH && [ -d "$CTL" ] && [ ! -L "$CTL" ] && [ -O "$CTL" ]; then
    SSH_KEEP="-o ControlMaster=auto -o ControlPersist=180 -o ControlPath=$CTL/%C"
fi
# shellcheck disable=SC2086
ssh $SSH_KEEP -tt -p "$P" -l "$U" "$SBC_IP" "echo $B64 | base64 -d > /tmp/oc-sbc-bootstrap.sh && sh /tmp/oc-sbc-bootstrap.sh $CH; rc=\$?; rm -f /tmp/oc-sbc-bootstrap.sh; exit \$rc" ||
    { echo "[API Server] WARNING: SBC setup failed."; exit 1; }
