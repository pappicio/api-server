#!/bin/sh
# Sent to the SBC and run there (as the normal user, e.g. pi) by scripts/install_sbc.sh:
# 1. removes the old Mode Monitor that earlier api-server versions installed
#    (systemd service klipper-mode-monitor + ~/klipper_mode_monitor)
# 2. installs the OC plugin manager for SBC (oc-plugin) if missing
# 3. installs the oc-tunneled-mode-monitor plugin through oc-plugin if missing
set -eu

PM_URL="https://github.com/pappicio/oc-plugin-manager-for-SBC-.git"
PM_DIR="$HOME/oc-plugin-manager-for-SBC"
MM_URL="https://github.com/pappicio/oc-tunneled-mode-monitor.git"
MM_ID="oc-tunneled-mode-monitor"
PATH="/usr/local/bin:$PATH"; export PATH

[ "$(id -u)" != 0 ] || { echo "ERROR: log in as the normal user (e.g. pi), not root"; exit 1; }

if [ -f /etc/systemd/system/klipper-mode-monitor.service ] || [ -d "$HOME/klipper_mode_monitor" ]; then
    echo ">>> removing the old Mode Monitor (klipper-mode-monitor service, ~/klipper_mode_monitor)"
    sudo systemctl disable --now klipper-mode-monitor.service >/dev/null 2>&1 || true
    sudo rm -f /etc/systemd/system/klipper-mode-monitor.service
    sudo systemctl daemon-reload
    rm -rf "$HOME/klipper_mode_monitor"
fi

if ! command -v oc-plugin >/dev/null 2>&1; then
    echo ">>> oc-plugin not found: installing OC plugin manager for SBC"
    command -v git >/dev/null 2>&1 || { echo ">>> installing git"; sudo apt-get update; sudo apt-get install -y git; }
    if [ -d "$PM_DIR/.git" ]; then
        git -C "$PM_DIR" pull --ff-only
    else
        rm -rf "$PM_DIR"
        git clone "$PM_URL" "$PM_DIR"
    fi
    sh "$PM_DIR/install.sh"
    command -v oc-plugin >/dev/null 2>&1 || { echo "ERROR: oc-plugin install failed"; exit 1; }
fi

if [ -d "$HOME/printer_data/plugins/$MM_ID" ]; then
    echo ">>> $MM_ID already installed"
else
    echo ">>> installing $MM_ID"
    oc-plugin install "$MM_URL"
fi
echo ">>> SBC done"
