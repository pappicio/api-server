"""The page "Creator + SBC" of the touchscreen.   make host; python3 tests/test_machine.py [BINARY]   (needs port 8765 free)"""
import json, os, shutil, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
bad, PAGE = [], "api-server"
printer = {"state": "standby", "busy": 0, "reboots": 0, "sbc": True}
screen = {"agent": None, "ask": [], "answers": [], "links": 0}


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else "   %s" % (detail,)))
    if not ok: bad.append(name)


def wait(test, seconds=9):
    end = time.time() + seconds
    while time.time() < end and not test(): time.sleep(0.05)
    return test()


class Moon(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def out(self, body, code=200):
        body = json.dumps(body).encode()
        self.send_response(code); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def frame(self):
        head = self.rfile.read(2); size = head[1] & 0x7F
        size = int.from_bytes(self.rfile.read(2), "big") if size == 126 else size
        mask = self.rfile.read(4); data = bytes(b ^ mask[k & 3] for k, b in enumerate(self.rfile.read(size)))
        return json.loads(data) if head[0] & 15 == 1 else self.frame()
    def tell(self, message):
        raw = json.dumps(message).encode()
        self.wfile.write(b"\x81" + (bytes([len(raw)]) if len(raw) < 126 else b"\x7e" + len(raw).to_bytes(2, "big")) + raw); self.wfile.flush()
    def do_GET(self):
        if self.path == "/websocket":
            self.send_response(101); self.end_headers(); self.close_connection = True
            screen["agent"] = self.frame()["params"]; screen["links"] += 1; me = screen["links"]
            self.tell({"jsonrpc": "2.0", "result": {"connection_id": 1}, "id": 1})
            while screen["links"] == me:
                if screen["ask"]:
                    self.tell(dict(screen["ask"].pop(0), jsonrpc="2.0", id=77)); screen["answers"].append(self.frame())
                time.sleep(0.02)
            return
        if self.path == "/machine/proc_stats":
            if not printer["sbc"]: return self.out({}, 503)
            return self.out({"result": {"moonraker_stats": [], "cpu_temp": 47.6, "system_uptime": 93784.5, "system_memory": {"total": 2097152, "available": 1048576, "used": 1},
                                        "system_cpu_usage": {"cpu": 12.4, "cpu0": 9}}})
        self.out({"result": {"status": {"print_stats": {"state": printer["state"]}, "webhooks": {"state": "ready"}, "idle_timeout": {"state": "Ready"},
                                        "pause_resume": {"is_paused": False}}}})
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if self.path == "/machine/reboot": printer["reboots"] += 1
        self.out({"result": "ok"})


server = ThreadingHTTPServer(("127.0.0.1", 0), Moon); threading.Thread(target=server.serve_forever, daemon=True).start()
F, data = "http://127.0.0.1:%d" % server.server_port, tempfile.mkdtemp()
oc, mark, PORT = data + "/oc", data + "/oc/tunneled/tunneled.sh", str(server.server_port)
for d in ("/bridge/cmd", "/tunneled"): os.makedirs(oc + d)
def script(path, text, mode=0o755):
    with open(path, "w") as f: f.write("#!/bin/sh\n" + text)
    os.chmod(path, mode)
script(oc + "/bridge/cmd/oc-happyscreen", 'echo "$*" >> %s/pages\necho page $2\n' % data)
script(mark, "", 0o644)
usb = data + "/usb"
def cable(there):
    shutil.rmtree(usb, ignore_errors=True); os.makedirs(usb + "/1-1")
    for n, v in (("idVendor", "1d6b"), ("idProduct", "0104" if there else "0002"), ("manufacturer", "c5-tunnel" if there else "Linux")):
        with open(usb + "/1-1/" + n, "w") as f: f.write(v + "\n")
cable(True)
service = subprocess.Popen([sys.argv[1] if len(sys.argv) > 1 else ROOT + "/build/api-server-native"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(
    os.environ, OC_API_BASE_DIR=oc, OC_MOONRAKER_HOST="127.0.0.1", OC_MOONRAKER_PORT=PORT, OC_SBC_MOONRAKER_PORT=PORT, OC_RADXA_HOST="127.0.0.1", OC_RADXA_PORT="1",
    OC_API_JOB_DIR=data + "/job", OC_API_WEBUI_DIRS=data, OC_USB_DEVICES=usb))


def pages():
    try:
        with open(data + "/pages") as f: return f.read().split("\n")[:-1]
    except OSError: return []


def call(path, body=None, guard=True):
    r = urllib.request.Request("http://127.0.0.1:8765/api/" + path, None if body is None else body if isinstance(body, bytes) else json.dumps(body).encode(), {"X-OC-Update": "1"} if guard else {})
    try:
        with urllib.request.urlopen(r, timeout=20) as x: return x.status, json.load(x)
    except urllib.error.HTTPError as e: return e.code, json.load(e)
    except OSError: return 0, {}


def touch(method, **params):
    count = len(screen["answers"]); screen["ask"].append({"method": method, "params": params})
    wait(lambda: len(screen["answers"]) > count); return screen["answers"][-1]


def state(): return touch("state")["result"]
def line(text, seconds=9): return wait(lambda: text in state()["line"]["text"], seconds)


ALL = ["creator", "sbc", "cpu", "mode", "reboot_sbc", "reboot_creator"]
try:
    check("starts", wait(lambda: call("happyscreen")[0] == 200, 20))
    got = call("happyscreen")[1]
    check("off until it is wanted", not got["on"] and got["items"] == [] and not pages() and screen["agent"] is None and not os.path.exists(oc + "/api-server-data"), got)
    check("what can be ticked", [p["id"] for p in got["parts"]] == ALL, got)
    check("another web page cannot", call("happyscreen", {"on": True}, guard=False)[0] == 403)
    got = call("happyscreen", {"on": True})[1]
    check("switched on: everything", got["items"] == ALL and wait(lambda: pages() == ["--own install " + PAGE]), (got, pages()))
    check("signed up to Moonraker", wait(lambda: screen["agent"]) and screen["agent"]["client_name"] == "oc_machines")
    b = touch("buttons")["result"]
    check("parts", [i["kind"] for i in b["items"]] == ["text", "text", "graph", "button", "button", "button"] and len(b["items"][2]["series"]) == 2 and b["items"][3]["confirm"], b)
    check("the two machines", wait(lambda: "sbc" in state()["values"]) and "RAM 1024 / 2048 MB" in state()["values"]["sbc"] and "48 \u00b0C" in state()["values"]["sbc"]
          and "up 1 d 2 h" in state()["values"]["sbc"] and "RAM" in state()["values"]["creator"], state())
    check("graph", wait(lambda: state()["values"]["cpu"][1] == 12.4 and state()["values"]["cpu"][0] is not False), state())
    check("SoC mode", line("SoC mode") and state()["values"]["mode"] == "Go to tunneled mode" and state()["hidden"] == [])
    printer["state"] = "printing"
    touch("tap", id="mode"); check("no switch during a print", line("blocked") and not os.access(mark, os.X_OK), state())
    touch("tap", id="reboot_creator"); check("no restart either", line("Not during a print"), state())
    touch("tap", id="reboot_sbc"); check("the SBC has no part in it: restarts", line("The SBC is restarting") and printer["reboots"] == 1, state())
    printer["state"] = "standby"
    printer["sbc"] = False
    check("SBC off", wait(lambda: "off, or not connected" in state()["values"].get("sbc", ""), 12) and state()["values"]["cpu"][1] is False and state()["hidden"] == ["reboot_sbc"], state())
    cable(False); r = urllib.request.Request("http://127.0.0.1:8765/api/mode/tunneled", b"", method="POST")
    try: code, said = 200, urllib.request.urlopen(r, timeout=20).read().decode()
    except urllib.error.HTTPError as e: code, said = e.code, e.read().decode()
    st = json.load(urllib.request.urlopen("http://127.0.0.1:8765/api/status", timeout=5))
    check("no USB cable: no button, no switch", "mode" in state()["hidden"] and code != 200 and "USB port" in said and not os.access(mark, os.X_OK) and st["usb_sbc"] is False, (code, said, state()))
    cable(True); check("the cable is back: so is the button", "mode" not in state()["hidden"], state())
    check("never to tunneled mode without the SBC", "turn it on first" in str(touch("tap", id="mode").get("error")) and not os.access(mark, os.X_OK))
    printer["sbc"] = True; wait(lambda: state()["hidden"] == [], 12)
    touch("tap", id="reboot_creator"); check("restart the Creator", line("The Creator is restarting"), state())
    touch("tap", id="mode")
    check("switch", wait(lambda: os.access(mark, os.X_OK)) and line("tunneled"), state())
    printer["state"] = "printing"
    wait(lambda: "Tunneled mode" in state()["line"]["text"], 20)
    touch("tap", id="reboot_sbc"); check("tunneled: the SBC is printing, no restart", line("Not during a print") and printer["reboots"] == 1, state())
    check("wrong requests", all("error" in touch(m, **a) for m, a in (("tap", {"id": "zz"}), ("tap", {"id": "sbc"}), ("tap", {"id": "cpu"}), ("x", {}))))
    call("happyscreen", {"on": False}); links = screen["links"]
    check("switched off: page away", wait(lambda: pages()[-1] == "--own remove " + PAGE), pages())
    screen["links"] += 1; time.sleep(3)
    check("and no agent any more", screen["links"] == links + 1)
finally:
    service.kill(); log = service.communicate()[0]
check("no errors in the log", "Sanitizer" not in log and "runtime error" not in log and "ERROR" not in log, log[-1500:])
print("ALL OK" if not bad else "FAILED: " + ", ".join(bad)); sys.exit(bool(bad))
