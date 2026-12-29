"""oc-midi-play as the bridge runs it: python3 test_midi_play.py BINARY [the oc-midi of a PC, to compare the sound]"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time

BIN = [os.path.abspath(sys.argv[1])] if os.path.isfile(sys.argv[1]) else sys.argv[1].split()      # also "qemu-mipsel-static -cpu P5600 bridge/oc-midi-play"
W = tempfile.mkdtemp(prefix="ocplay."); fails = []; state = {"print": "standby", "cut": False}
def check(name, good, extra=""):
    print(("PASS " if good else "FAIL ") + name + ("" if good else "   " + str(extra)))
    if not good: fails.append(name)
def var(n):
    out = [n & 0x7f]
    while n > 127: n >>= 7; out.insert(0, n & 0x7f | 0x80)
    return bytes(out)
def midi(notes, ticks=480):
    t = b"".join(var(0) + bytes([0x90, n, 100]) + var(ticks) + bytes([0x80, n, 0]) for n in notes) + b"\0\xff\x2f\0"
    return b"MThd\0\0\0\x06\0\0\0\x01\x01\xe0MTrk" + len(t).to_bytes(4, "big") + t
SONGS = {"short.mid": midi([60, 64]), "long.mid": midi([60, 62] * 60), "bad.mid": b"nothing", "empty.mid": midi([])}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        code, b = 200, b""
        if self.path.startswith("/printer/"): b = json.dumps({"result": {"status": {"print_stats": {"state": state["print"]}}}}).encode()
        else:
            b = SONGS.get(self.path.split("file=")[1]); code = 200 if b else 404; b = b or b"{}"
        self.send_response(code); self.send_header("Content-Length", str(len(b) + (9 if state["cut"] else 0))); self.end_headers(); self.wfile.write(b)
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H); threading.Thread(target=srv.serve_forever, daemon=True).start(); PORT = srv.server_port
os.makedirs(W + "/bin"); os.makedirs(W + "/tmp")
with open(W + "/bin/cmd_pwm", "w") as f: f.write('#!/bin/sh\necho "$@" >> %s/cmd.log\n[ $1 != config ]\n' % W)
os.chmod(W + "/bin/cmd_pwm", 0o755); mark = W + "/tunneled.sh"; open(mark, "w").close(); os.chmod(mark, 0o755)
ENV = dict(os.environ, PATH=W + "/bin:" + os.environ["PATH"], OC_MIDI_TMP=W + "/tmp", OC_MIDI_TUNNEL_MARK=mark, OC_MIDI_MOON_PORT=str(PORT), OC_BRIDGE_PEER="127.0.0.1", OC_MIDI_PWM_DUMP=W + "/pwm")
def ask(text, **env):
    r = subprocess.run(BIN, input=text, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=dict(ENV, **env), timeout=30); return r.returncode, (r.stdout + r.stderr).strip()
def cmds():
    with open(W + "/cmd.log") as f: return f.read().split("\n")[:-1]
def wait(ok, s=6):
    end = time.time() + s
    while time.time() < end and not ok(): time.sleep(0.05)
    return ok()
def alive(): return subprocess.run(["pgrep", "-x", "oc-midi-play"], stdout=subprocess.PIPE, text=True).stdout.split()
play = "play %d %%s 1 80 12 0" % PORT
try:
    check("idle", ask("state") == (0, "idle"))
    t = time.time(); got = ask(play % "short.mid"); check("play: answers at once", got == (0, "playing short.mid 1.0") and time.time() - t < 3, got)
    check("idle at the end", wait(lambda: ask("state") == (0, "idle")) and wait(lambda: os.path.getsize(W + "/pwm") == 2 * 16 * 1001), os.path.exists(W + "/pwm") and os.path.getsize(W + "/pwm"))
    check("driver: set up, on, off", cmds()[0].startswith("config pc12") and "enable_channels pc12" in cmds() and cmds()[-1] == "disable_channels pc12", cmds())
    hold = {"OC_MIDI_PWM_WAIT": "1"}
    ask(play % "long.mid", **hold); check("playing", ask("state") == (0, "playing long.mid"), ask("state"))
    t = time.time(); got = ask(play % "short.mid", **hold); check("another song: the first one stops", got[0] == 0 and time.time() - t < 3 and ask("state") == (0, "playing short.mid"), (got, ask("state")))
    check("set up once for each start of the printer", sum(c.startswith("config") for c in cmds()) == 1)
    check("stop", ask("stop") == (0, "stopped") and ask("state") == (0, "idle") and wait(lambda: not alive()) and cmds()[-1] == "disable_channels pc12", alive())
    ask(play % "short.mid", **hold); state["print"] = "printing"; check("a print starts: silence", wait(lambda: ask("state") == (0, "idle")) and wait(lambda: not alive()))
    check("not while printing", ask(play % "short.mid") == (1, "Not while printing")); state["print"] = "standby"
    check("files", [ask(play % f)[1] for f in ("bad.mid", "empty.mid", "none.mid")] == ["not a MIDI file", "no notes in this file", "the song cannot be read from the SBC"], [ask(play % f)[1] for f in ("bad.mid", "empty.mid", "none.mid")])
    state["cut"] = True; check("cut on the way", ask(play % "short.mid")[0] == 1); state["cut"] = False
    check("bad requests", all(ask(x)[0] == 1 for x in ("", "x", "play", play % "../a.mid", play % "a%20.mid", "play %d short.mid 99 80 12 0" % PORT, "play %d short.mid nan 80 0 0" % PORT, "play %d short.mid 1 0 0 0" % PORT, "play 0 short.mid 1 80 0 0", "z" * 5000)))
    env = dict(ENV); env.pop("OC_MIDI_PWM_DUMP"); r = subprocess.run(BIN, input=play % "short.mid", stdout=subprocess.PIPE, text=True, env=env)
    check("no driver: it is said", wait(lambda: ask("state")[1].startswith("error can't open")), ask("state"))
    os.chmod(mark, 0o644); check("SoC mode: refused", ask(play % "short.mid")[0] == 1)
finally: subprocess.run(["pkill", "-x", "oc-midi-play"]); shutil.rmtree(W, 1)
print("%d FAILURES" % len(fails) if fails else "ALL OK"); sys.exit(bool(fails))
