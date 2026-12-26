#!/bin/sh
# Sent to the SBC and run there (as the normal user, e.g. pi) by scripts/install_sbc.sh:
#   sh oc-sbc-bootstrap.sh [CREATOR_HOST]
# 1. removes leftovers of older versions (klipper-mode-monitor and
#    oc-tunneled-tools systemd services)
# 2. oc-plugin: OpenCreator's own one (opencreator-tunnel) if there is, else the OC plugin manager for SBC
# 3. installs oc-tunneled-mdns (mDNS, SBC side) only if missing
# 4. oc-tunneled-mode-monitor: oc-plugin update if already there, else install.
#    A local copy (not a git checkout) is reinstalled from GitHub, keeping its
#    data, so oc-plugin update works from then on.
set -eu

PM_URL="${OC_PM_URL:-https://github.com/pappicio/oc-plugin-manager-for-SBC-.git}"
PM_DIR="$HOME/oc-plugin-manager-for-SBC"
MDNS_URL="${OC_MDNS_SBC_URL:-https://github.com/pappicio/oc-tunneled-mdns.git}"
MM_URL="${OC_MM_URL:-https://github.com/pappicio/oc-tunneled-mode-monitor.git}"
PLUGINS="${OC_PLUGINS_DIR:-}"
CART="$HOME/opencreator-tunnel/pi/plugin-manager/install.sh"
MARK="Written by OpenCreator's pi/plugin-manager/install.sh"

OC_NO_PEER=1
OC_MDNS_NO_PEER=1        # we come from the Creator: no SSH back to it
OC_MDNS_CREATOR_IP="${1:-}"
export OC_NO_PEER OC_MDNS_NO_PEER OC_MDNS_CREATOR_IP
PATH="/usr/local/bin:$PATH"; export PATH

[ "$(id -u)" != 0 ] || { echo "ERROR: log in as the normal user (e.g. pi), not root"; exit 1; }

# ---- 1. leftovers of older versions --------------------------------------
if [ -f /etc/systemd/system/klipper-mode-monitor.service ] || [ -d "$HOME/klipper_mode_monitor" ]; then
    echo ">>> removing the old Mode Monitor (klipper-mode-monitor service, ~/klipper_mode_monitor)"
    sudo systemctl disable --now klipper-mode-monitor.service >/dev/null 2>&1 || true
    sudo rm -f /etc/systemd/system/klipper-mode-monitor.service
    sudo systemctl daemon-reload
    rm -rf "$HOME/klipper_mode_monitor"
fi
if [ -f /etc/systemd/system/oc-tunneled-tools.service ]; then
    echo ">>> removing the old oc-tunneled-tools service"
    sudo systemctl disable --now oc-tunneled-tools.service >/dev/null 2>&1 || true
    sudo rm -f /etc/systemd/system/oc-tunneled-tools.service
    sudo systemctl daemon-reload
    sudo systemctl reset-failed >/dev/null 2>&1 || true
fi

# ---- 2. oc-plugin (install or update: its install.sh is re-runnable) -----
command -v git >/dev/null 2>&1 || { echo ">>> installing git"; sudo apt-get update; sudo apt-get install -y git; }
official() { OCP=$(command -v oc-plugin 2>/dev/null) && grep -qF "$MARK" "$OCP"; }
if ! command -v oc-plugin >/dev/null 2>&1 && [ -f "$CART" ]; then
    echo ">>> installing the OpenCreator oc-plugin"
    # the plugins that are already there stay where they are
    for d in "$HOME"/printer_data/plugins/*/opencreator-plugin.json; do
        [ ! -f "$d" ] || { OC_PLUGINS_DIR="$HOME/printer_data/plugins"; export OC_PLUGINS_DIR; }
    done
    sh "$CART" || true
fi
if official; then
    echo ">>> OpenCreator oc-plugin: it updates with opencreator-updater"
elif [ -d "$PM_DIR/.git" ]; then
    echo ">>> updating OC plugin manager for SBC"
    git -C "$PM_DIR" pull --ff-only || echo "WARNING: git pull failed, using the local copy"
else
    echo ">>> installing OC plugin manager for SBC"
    rm -rf "$PM_DIR"
    git clone "$PM_URL" "$PM_DIR"
fi
official || sh "$PM_DIR/install.sh"
command -v oc-plugin >/dev/null 2>&1 || { echo "ERROR: oc-plugin install failed"; exit 1; }
# the folder that this oc-plugin uses
[ -n "$PLUGINS" ] || PLUGINS=$(sed -n "s/^export OC_PLUGINS_DIR='\(.*\)'\$/\1/p" "$(command -v oc-plugin)")
[ -n "$PLUGINS" ] || PLUGINS="$HOME/printer_data/plugins"

# ---- 3. oc-tunneled-mdns: only if missing -------------------------------
if [ -d "$PLUGINS/oc-tunneled-mdns" ]; then
    echo ">>> oc-tunneled-mdns already installed"
else
    echo ">>> installing oc-tunneled-mdns"
    oc-plugin install "$MDNS_URL" || echo "WARNING: oc-tunneled-mdns not installed (not required)"
fi

# ---- 4. oc-tunneled-mode-monitor: update if there, else install --------
MM_ID=oc-tunneled-mode-monitor
if [ -d "$PLUGINS/$MM_ID/.git" ]; then
    echo ">>> updating $MM_ID"
    oc-plugin update "$MM_ID"
elif [ -d "$PLUGINS/$MM_ID" ]; then
    echo ">>> $MM_ID is a local copy: reinstalling it from GitHub (data kept)"
    oc-plugin remove "$MM_ID" --keep-data
    oc-plugin install "$MM_URL"
else
    echo ">>> installing $MM_ID"
    oc-plugin install "$MM_URL"
fi
echo ">>> SBC done"
