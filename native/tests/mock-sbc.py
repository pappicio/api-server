#!/usr/bin/env python3
from http.server import BaseHTTPRequestHandler, HTTPServer
import base64, json, time
state = {
    "tool": b"Total: 10\nT0: 1\nT1: 2\nT2: 3\nT3: 4\n",
    "nozzle": {"nozzle_seconds_t0": 11, "nozzle_seconds_t1": 22, "nozzle_seconds_t2": 33, "nozzle_seconds_t3": 44},
    "firmware": {"extruder.json": (b'{"remote":2}', 1700000000000000000), "zoffset.json": None},
    "zsafe": None,
}
class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_): pass
    def send(self, code, body, ctype="application/json"):
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        if self.path == "/api/status": self.send(200, b'{"mode":"soc"}'); return
        if self.path == "/api/toolchanges": self.send(200, state["tool"], "text/plain"); return
        if self.path == "/api/nozzle_hours": self.send(200, json.dumps(state["nozzle"]).encode()); return
        if self.path == "/api/firmware_res":
            files = {}
            for name, item in state["firmware"].items():
                files[name] = {"exists": False, "mtime_ns": None, "data": None} if item is None else {"exists": True, "mtime_ns": item[1], "data": base64.b64encode(item[0]).decode()}
            self.send(200, json.dumps({"success": True, "files": files}).encode()); return
        if self.path == "/api/zsafe":
            if state["zsafe"] is None: self.send(404, b'{"success":false,"exists":false}')
            else: self.send(200, state["zsafe"])
            return
        if self.path == "/test/nozzle":
            self.send(200, json.dumps(state["nozzle"]).encode()); return
        if self.path == "/test/zsafe":
            self.send(200, state["zsafe"] or b"none", "text/plain"); return
        if self.path == "/test/state":
            data = {k: (base64.b64encode(v[0]).decode() if v else None) for k,v in state["firmware"].items()}
            self.send(200, json.dumps(data).encode()); return
        self.send(404, b'{}')
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        if self.path == "/api/toolchanges": state["tool"] = body; self.send(200, b'{"success":true,"changed":true}'); return
        if self.path == "/api/nozzle_hours": state["nozzle"] = json.loads(body); self.send(200, b'{"success":true,"changed":true}'); return
        if self.path == "/api/firmware_res":
            p = json.loads(body); state["firmware"][p["filename"]] = (base64.b64decode(p["data"]), p["mtime_ns"])
            self.send(200, json.dumps({"success":True,"filename":p["filename"]}).encode()); return
        if self.path == "/api/zsafe": state["zsafe"] = body; self.send(200, b'{"success":true}'); return
        if self.path == "/test/set-zsafe": state["zsafe"] = body or None; self.send(200, b'{}'); return
        if self.path == "/test/set-firmware":
            p = json.loads(body); state["firmware"][p["filename"]] = (p["data"].encode(), time.time_ns())
            self.send(200, b'{}'); return
        if self.path == "/test/set-nozzle":
            state["nozzle"] = {"nozzle_seconds_t0": 11, "nozzle_seconds_t1": 22, "nozzle_seconds_t2": 33, "nozzle_seconds_t3": 44}
            self.send(200, b'{}'); return
        if self.path == "/test/set-tool-high":
            state["tool"] = b"Total: 20\nT0: 5\nT1: 5\nT2: 5\nT3: 5\n"
            self.send(200, b'{}'); return
        if self.path == "/test/set-nozzle-mixed":
            state["nozzle"] = {"nozzle_seconds_t0": 900, "nozzle_seconds_t1": 0, "nozzle_seconds_t2": 0, "nozzle_seconds_t3": 0}
            self.send(200, b'{}'); return
        if self.path == "/test/set-tool":
            state["tool"] = b"Total: 10\nT0: 1\nT1: 2\nT2: 3\nT3: 4\n"
            self.send(200, b'{}'); return
        if self.path == "/test/set-invalid-tool":
            state["tool"] = b"Total: invalid\n"
            self.send(200, b'{}'); return
        self.send(404, b'{}')
    def do_DELETE(self):
        if self.path == "/api/zsafe": state["zsafe"] = None; self.send(200, b'{"success":true}'); return
        self.send(404, b'{}')
HTTPServer(("127.0.0.1", 17126), Handler).serve_forever()
