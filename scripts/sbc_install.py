#!/usr/bin/env python3
"""Helper for scripts/install_sbc.sh (runs on the Creator 5).

  name     print the SBC host name (api-server.json remote_host or default)
  detect   print the SBC IPv4 if its Moonraker answers, else exit 1
  payload  print the script to run on the SBC (mode monitor tarball inline)
"""
import base64
import io
import ipaddress
import json
import os
import socket
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
API_CONFIG = "/usr/data/opencreator/api-server.json"
AVAHI_RESOLVER = "/opt/bin/avahi-resolve-host-name"
DEFAULT_HOST = "opencreatorsbc.local"
FILES = ("klipper_mode_monitor.py", "install.sh", "uninstall.sh")
DIRS = ("backend", "frontend", "integration")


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


def tarball():
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        paths = [ROOT / "sbc" / name for name in FILES]
        for d in DIRS:
            paths += sorted(p for p in (ROOT / "sbc" / d).rglob("*") if p.is_file())
        for path in paths:
            if path.suffix == ".pyc" or "__pycache__" in path.parts:
                continue
            info = tar.gettarinfo(str(path), arcname=str(path.relative_to(ROOT / "sbc")))
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mode = 0o755 if path.suffix == ".sh" else 0o644
            with open(path, "rb") as f:
                tar.addfile(info, f)
    return base64.encodebytes(buf.getvalue()).decode("ascii")


def payload():
    creator = os.environ.get("OC_CREATOR_HOST", "").strip()
    apply_script = (ROOT / "scripts" / "sbc_apply.sh").read_text(encoding="utf-8")
    sys.stdout.write("OC_CREATOR_HOST='%s'\nexport OC_CREATOR_HOST\n" % creator.replace("'", ""))
    sys.stdout.write(apply_script)
    sys.stdout.write("\nOC_UNPACK <<'OC_PAYLOAD_EOF'\n%sOC_PAYLOAD_EOF\n" % tarball())


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "name":
        print(sbc_host())
    elif cmd == "detect":
        ip = detect()
        if not ip:
            raise SystemExit(1)
        print(ip)
    elif cmd == "payload":
        payload()
    else:
        raise SystemExit("usage: sbc_install.py name|detect|payload")
