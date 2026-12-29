"""bridge/oc-screen as the API Server runs it, on a simulated printer: fake screens, oc-switchscreen, Moonraker.
Usage: python3 test_oc_screen.py   (sh: OC_TEST_SH, for example "busybox sh")"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
SH = (os.environ.get("OC_TEST_SH") or "sh").split()
root = tempfile.mkdtemp(prefix="ocscr."); D = root + "/usr/data"; OC = D + "/opencreator"; tmp = root + "/tmp"
fails = []


def check(name, good, extra=""):
    print(("PASS " if good else "FAIL ") + name + ("" if good else "   " + str(extra)))
    if not good: fails.append(name)


def put(path, text, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f: f.write(text)
    os.chmod(path, mode)


def get(path):
    with open(path) as f: return f.read()


state = {"print": "standby", "posts": []}


class Moonraker(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def out(self, b):
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self): self.out(json.dumps({"result": {"status": {"print_stats": {"state": state["print"]}}}}, separators=(",", ":")).encode())
    def do_POST(self): state["posts"].append(self.path); self.out(b"{}")


server = http.server.ThreadingHTTPServer(("0.0.0.0", 0), Moonraker)
threading.Thread(target=server.serve_forever, daemon=True).start()
script = root + "/oc-screen"
text = get(HERE + "/../../bridge/oc-screen").replace("\nMR=7125\n", "\nMR=%d\n" % server.server_port)
assert "MR=%d" % server.server_port in text
put(script, text, 0o755)
os.makedirs(tmp)
ENV = dict(os.environ, OC_ROOT=root, OC_SCREEN_TMP=tmp, OC_BRIDGE_PEER="127.0.0.1")

NAMES = {"happy": ("happyscreen/happyscreen", "42-happyscreen.sh", "happy"), "grumpy": ("grumpyscreen/grumpyscreen", "40-grumpyscreen.sh", "yes"),
         "helix": ("helixscreen/bin/helix-screen", "41-helixscreen.sh", "helix")}
for name, (binary, start, _) in NAMES.items():
    put("%s/%s" % (D, binary), "#!/bin/sh\nexec sleep 300\n", 0o755 if name == "happy" else 0o644)
    put("%s/startup/scripts/%s" % (OC, start), "while true; do sh %s/%s; sleep 1; done\n" % (D, binary))
for name in ("happyscreen", "grumpyscreen"):
    put("%s/klipper/config/%s.cfg" % (OC, name), "[main]\nhost: keep\n[moonraker]\nhost: 127.0.0.1  # mine\nport: 7125\n")
put(D + "/helixscreen/config/settings.json", json.dumps({"active_printer_id": "a", "printers": {"a": {"moonraker_host": "127.0.0.1", "x": 1}}}))
put(OC + "/install.json", '{\n  "touchscreen": "happy"\n}\n')
put(OC + "/api-server.json", '{"remote_host": "127.0.0.9"}')
put(OC + "/klipper/config/api-server/api-server.cfg", "")
os.makedirs(OC + "/bridge")
os.makedirs(D + "/python-hf/bin"); os.symlink(sys.executable, D + "/python-hf/bin/python3")
# what Cart's oc-switchscreen does (it knows happyscreen)
put(OC + "/startup/commands/oc-switchscreen", """#!/bin/sh
echo "$1" >> %(r)s/switches
[ ! -f %(r)s/refuse ] || { echo "oc-switchscreen: a print is running; switch after it ends" >&2; exit 1; }
case $1 in happy) s=42-happyscreen.sh r=happy;; grumpy) s=40-grumpyscreen.sh r=yes;; helix) s=41-helixscreen.sh r=helix;; esac
pkill -f %(oc)s/startup/scripts/4 ; pkill -f "%(d)s/[a-z]*screen/"; sleep 0.3
sed -i "s/\\"touchscreen\\": *\\"[^\\"]*\\"/\\"touchscreen\\": \\"$r\\"/" %(oc)s/install.json
(setsid sh %(oc)s/startup/scripts/$s > /dev/null 2>&1 < /dev/null &)
echo "$1 is on"
""" % {"r": root, "oc": OC, "d": D}, 0o755)


def ask(what, **env):
    r = subprocess.run(SH + [script] if SH != ["sh"] else [script], input=what, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=dict(ENV, **env), timeout=60)
    return r.returncode, (r.stdout + r.stderr).strip()


def status(): return json.loads(ask("status")[1])


def settle():
    time.sleep(1)
    for _ in range(60):
        s = status()
        if not s["busy"]: return s
        time.sleep(0.5)
    return s


def switches():
    try: return get(root + "/switches").split()
    except OSError: return []


try:
    subprocess.Popen(["sh", OC + "/startup/scripts/42-happyscreen.sh"], stdout=subprocess.DEVNULL, start_new_session=True); time.sleep(0.5)
    s = status()
    check("status", s["mode"] == "soc" and s["running"] == "happy" and s["installed"] == ["happy", "grumpy", "helix"] and not s["busy"], s)
    check("nonsense refused", ask("rm -rf /")[0] == 1 and ask("")[0] == 1)

    code, said = ask("on")
    cfg = OC + "/klipper/config/api-server/oc-tunneled-display-manager.cfg"
    check("on: macros written, Klipper restarted", code == 0 and get(cfg).count("[gcode_macro SCREEN_") == 3 and len(state["posts"]) == 1 and "RESTART" in state["posts"][0], (said, state))
    ask("on"); check("on again: nothing changes", len(state["posts"]) == 1)

    t = time.time(); code, said = ask("grumpy"); quick = time.time() - t
    s = settle()
    check("switch: answer at once, then done", code == 0 and quick < 4 and s["running"] == "grumpy" and s["screen"] == "grumpy" and s["last"] == "grumpy is on", (quick, said, s))
    check("the one turned off cannot start", not os.access(D + "/happyscreen/happyscreen", os.X_OK) or os.stat(D + "/happyscreen/happyscreen").st_mode & 0o111 == 0)
    n = len(switches()); check("already on: nothing is done", ask("grumpy") == (0, "grumpy is already on") and len(switches()) == n)

    state["print"] = "printing"
    put(OC + "/screen", "helix\n")
    code, said = ask("helix")
    check("during a print: refused, the file says the one that is on", code == 1 and "print" in said and get(OC + "/screen") == "grumpy\n" and len(switches()) == n, said)
    state["print"] = "standby"

    # to tunneled: the start of the API Server
    put(OC + "/tunneled/tunneled.sh", "", 0o755)
    check("boot", ask("boot") == (0, "")); s = settle()
    c = get(OC + "/klipper/config/grumpyscreen.cfg")
    check("tunneled: Moonraker of the SBC, the rest is kept", "host: 127.0.0.9  # mine" in c and "host: keep" in c and "thumbnail_path: " in c and s["running"] == "grumpy" and s["mode"] == "tunneled", (c, s))
    n = len(switches()); ask("address"); settle(); check("address again: the screen is not touched", len(switches()) == n)
    ask("helix"); s = settle()
    h = json.loads(get(D + "/helixscreen/config/settings.json"))["printers"]["a"]
    check("helix, with its own settings", s["running"] == "helix" and h == {"moonraker_host": "127.0.0.9", "x": 1}, (s, h))
    state["print"] = "paused"; check("tunneled: the print of the machine that asks", ask("happy", OC_BRIDGE_PEER="127.0.0.9")[0] == 1); state["print"] = "standby"

    # back to SoC
    os.chmod(OC + "/tunneled/tunneled.sh", 0o644); ask("boot"); settle()
    check("SoC: this machine again", json.loads(get(D + "/helixscreen/config/settings.json"))["printers"]["a"]["moonraker_host"] == "127.0.0.1")

    put(root + "/refuse", ""); ask("happy"); s = settle(); os.unlink(root + "/refuse")
    check("refused by oc-switchscreen: the old one stays, and why", s["running"] == "helix" and s["screen"] == "helix" and "a print is running" in s["last"], s)
    subprocess.run(["pkill", "-f", OC + "/startup/scripts/4"]); subprocess.run(["pkill", "-f", D + "/[a-z]*screen/"]); time.sleep(0.5)
    put(root + "/refuse", ""); ask("happy"); s = settle(); os.unlink(root + "/refuse")
    check("never without a screen", s["running"] == "helix", s)
    check("get: nothing missing", ask("get") == (0, "all the screens are there"))
    os.rename(D + "/grumpyscreen/grumpyscreen", D + "/away"); check("one that is not there: refused", ask("grumpy") == (1, "grumpy is not installed")); os.rename(D + "/away", D + "/grumpyscreen/grumpyscreen")

    os.makedirs(tmp + "/.oc-screen.lock"); put(tmp + "/.oc-screen.lock/pid", "999999\n")
    ask("happy"); check("a lock left behind does not stop it", settle()["running"] == "happy")

    put(OC + "/plugins/display-manager/opencreator-plugin.json", "{}"); n = len(switches())
    ask("grumpy"); check("own Display Manager: only the file", get(OC + "/screen") == "grumpy\n" and len(switches()) == n)
    check("own Display Manager: not on", ask("on")[0] == 1)
    shutil.rmtree(OC + "/plugins"); put(OC + "/screen", "happy\n")

    code, said = ask("off"); check("off", code == 0 and not os.path.exists(cfg) and not os.path.exists(OC + "/bridge/oc-screen.on") and status()["running"] == "happy", said)
    n = len(switches()); ask("boot"); settle(); check("off: boot does nothing", len(switches()) == n)
finally:
    subprocess.run(["pkill", "-f", root]); print(get(tmp + "/oc-display-manager.log") if fails else "")
    shutil.rmtree(root, ignore_errors=True)
print("%d FAILURES" % len(fails) if fails else "ALL OK"); sys.exit(bool(fails))
