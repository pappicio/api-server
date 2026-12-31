#!/usr/bin/env python3
"""Helper for scripts/install_sbc.sh (runs on the Creator 5).

  name     print the address of the SBC: the link, else api-server.json remote_host, else its name
  detect   print the SBC IPv4 if its Moonraker answers, else exit 1
  current  exit 0 if the plugins of that SBC (IP) are there and new enough, so that no SSH is needed
"""
import ipaddress
import json
import os
import socket
import subprocess
import sys
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import oc_net  # noqa: E402

API_CONFIG = "/usr/data/opencreator/api-server.json"
AVAHI_RESOLVER = "/opt/bin/avahi-resolve-host-name"
DEFAULT_HOST = "opencreatorsbc.local"
# Oldest versions this API Server works with. Raise them when it needs something newer on the SBC.
SBC_NEEDS = {"oc-plugin-manager-for-SBC": None, "oc-tunneled-mode-monitor": (2, 7, 3)}


def sbc_host():
    try:
        with open(API_CONFIG, encoding="utf-8") as f:
            host = str(json.load(f).get("remote_host", "")).strip()
    except (OSError, ValueError, AttributeError):
        host = ""
    return oc_net.linked() or host or DEFAULT_HOST


def resolve(host):
    try:
        return ipaddress.ip_address(host)
    except ValueError:
        pass
    known = oc_net.known(host)
    if known:
        return ipaddress.ip_address(known)
    try:
        out = subprocess.run([AVAHI_RESOLVER, "-4", host], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, universal_newlines=True, timeout=10)
        parts = out.stdout.split()
        if out.returncode == 0 and len(parts) >= 2:
            return ipaddress.ip_address(parts[1])
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    try:
        return ipaddress.ip_address(socket.gethostbyname(host))
    except (OSError, ValueError):
        return None


def detect():
    address = resolve(sbc_host())
    if address is None or address.is_loopback or address.version != 4:
        return None
    try:
        with urllib.request.urlopen("http://%s:7125/server/info" % address, timeout=4) as r:
            if r.status != 200:
                return None
    except Exception:
        return None
    return str(address)


def current(ip):
    """The Mode Monitor lists the plugins installed on the SBC, with their versions."""
    try:
        with urllib.request.urlopen("http://%s:8765/api/sbc-plugins" % ip, timeout=8) as r:
            there = {p.get("id"): p for p in json.load(r)["plugins"] if p.get("installed", True)}
        for pid, oldest in SBC_NEEDS.items():
            if pid not in there:
                return False
            if oldest and tuple(int(x) for x in there[pid]["version"].split(".")) < oldest:
                return False
        return True
    except Exception:
        return False


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "name":
        print(sbc_host())
    elif cmd == "detect":
        ip = detect()
        if not ip:
            raise SystemExit(1)
        print(ip)
    elif cmd == "current" and len(sys.argv) > 2:
        raise SystemExit(0 if current(sys.argv[2]) else 1)
    else:
        raise SystemExit("usage: sbc_install.py name|detect|current IP")
