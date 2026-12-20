#!/usr/bin/env python3
"""Helper for scripts/install_sbc.sh (runs on the Creator 5).

  name     print the SBC host name (api-server.json remote_host or default)
  detect   print the SBC IPv4 if its Moonraker answers, else exit 1
"""
import ipaddress
import json
import socket
import subprocess
import sys
import urllib.request

API_CONFIG = "/usr/data/opencreator/api-server.json"
AVAHI_RESOLVER = "/opt/bin/avahi-resolve-host-name"
DEFAULT_HOST = "opencreatorsbc.local"


def sbc_host():
    try:
        with open(API_CONFIG, encoding="utf-8") as f:
            host = str(json.load(f).get("remote_host", "")).strip()
    except (OSError, ValueError, AttributeError):
        host = ""
    return host or DEFAULT_HOST


def resolve(host):
    try:
        return ipaddress.ip_address(host)
    except ValueError:
        pass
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




if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "name":
        print(sbc_host())
    elif cmd == "detect":
        ip = detect()
        if not ip:
            raise SystemExit(1)
        print(ip)
    else:
        raise SystemExit("usage: sbc_install.py name|detect")
