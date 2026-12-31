# API Server - in SoC mode, tells the notifier of the SBC (oc-tunneled-notifier) which macros are run on this printer, and
# passes on the notifications of the plugins that call 127.0.0.1:8888. It does nothing if opencreator_notifier is here.
import http.server
import json
import logging
import os
import queue
import re
import subprocess
import threading
import time
import urllib.error
import urllib.request

logger = logging.getLogger(__name__)
ROOT = os.environ.get("OC_ROOT", "/usr/data/opencreator")
SBC = "opencreatorsbc.local"
RESOLVER = "/opt/bin/avahi-resolve-host-name"
PORT = 8888
WATCH_SECONDS = 30              # how often the list of the macros to report is read
EVENT_MAX = 3 * 1024 * 1024
IPV4 = re.compile(r"\b\d{1,3}(?:\.\d{1,3}){3}\b")
LINKS = (os.path.join(ROOT, "plugins", ".link.json"),)


def linked():
    """The other machine's address in OpenCreator's own link (oc-plugin link), or ""."""
    for path in LINKS:
        try:
            with open(path, encoding="utf-8") as f:
                link = json.load(f)
            ip = str(link.get("address") or "")
            if link.get("key") and IPV4.fullmatch(ip):
                return ip
        except (OSError, ValueError, AttributeError):
            pass
    return ""


def own_notifier():
    return os.path.isfile(os.path.join(ROOT, "plugins", "opencreator_notifier", "opencreator-plugin.json"))


def resolve(host):
    """IPv4 or "". The libc of the printer does not know .local names: Avahi does."""
    if IPV4.fullmatch(host):
        return host
    try:
        out = subprocess.run([RESOLVER, "-4", host], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             universal_newlines=True, timeout=6).stdout
    except (OSError, subprocess.SubprocessError):
        return ""
    found = IPV4.search(out)
    return found.group(0) if found else ""


def sbc_address():
    """The link, else the name, else the address in api-server.json."""
    ip = linked() or resolve(SBC)
    if ip:
        return ip
    try:
        with open(os.path.join(ROOT, "api-server.json"), encoding="utf-8") as f:
            return resolve(str(json.load(f).get("remote_host") or "").strip())
    except (OSError, ValueError, AttributeError):
        return ""


class Sbc:
    """The notifier of the SBC. One for the process: Klipper's RESTART builds its objects again."""

    def __init__(self):
        self.ip = ""
        self.macros = frozenset()
        self.queue = queue.Queue(maxsize=64)
        self.server = None

    def start(self):
        threading.Thread(target=self._watch, name="oc-sbc-notifier-watch", daemon=True).start()
        threading.Thread(target=self._send, name="oc-sbc-notifier-send", daemon=True).start()
        try:
            self.server = RelayServer(("127.0.0.1", PORT), Relay)
        except OSError as exc:
            logger.warning("OC SBC notifier: port %d not available: %s", PORT, exc)
            return
        threading.Thread(target=self.server.serve_forever, name="oc-sbc-notifier-relay", daemon=True).start()

    def request(self, path, data=None, timeout=5):
        if not self.ip:
            raise OSError("SBC not found")
        request = urllib.request.Request("http://%s:%d%s" % (self.ip, PORT, path), data=data,
                                         headers={"Content-Type": "application/json"})
        with urllib.request.urlopen(request, timeout=timeout) as r:
            return r.status, r.read(65536)

    def _watch(self):
        there = None
        while True:
            try:
                if not self.ip:
                    self.ip = sbc_address()
                data = json.loads(self.request("/api/macro-watch")[1].decode("utf-8"))
                self.macros = frozenset(str(name).upper() for name in data["macros"])
                ok = True
            except Exception as exc:        # SBC off, or without that notifier: silent until it is there
                self.ip, self.macros, ok = "", frozenset(), False
                logger.debug("OC SBC notifier: %s", exc)
            if ok != there and (ok or there):
                logger.info("OC SBC notifier: %s", "connected to the SBC" if ok else "the SBC does not answer")
            there = ok
            time.sleep(WATCH_SECONDS)

    def report(self, name):
        if name in self.macros:
            try:
                self.queue.put_nowait(name)
            except queue.Full:
                logger.warning("OC SBC notifier: queue full, %s skipped", name)

    def _send(self):
        while True:
            name = self.queue.get()
            try:
                self.request("/api/macro-event", json.dumps({"name": name}).encode("utf-8"))
            except Exception as exc:
                logger.warning("OC SBC notifier: %s not reported: %s", name, exc)


class Relay(http.server.BaseHTTPRequestHandler):
    """Plugins call 127.0.0.1:8888 as with a notifier here."""
    timeout = 10

    def _reply(self, status, body):
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        try:
            size = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            size = 0
        if self.path != "/api/plugin-event" or self.headers.get("Origin"):
            return self._reply(404, b'{"error": "Not found"}')
        if not 0 < size <= EVENT_MAX:
            return self._reply(400, b'{"error": "Invalid plugin event size"}')
        data = self.rfile.read(size)
        try:
            status, body = sbc.request(self.path, data, 8)
        except urllib.error.HTTPError as exc:
            status, body = exc.code, exc.read(65536)
        except Exception:
            status, body = 503, b'{"error": "The notifier of the SBC does not answer"}'
        self._reply(status, body)

    def log_message(self, *args):
        pass


class RelayServer(http.server.ThreadingHTTPServer):
    daemon_threads = True


sbc = None


class OCSbcNotifier:
    def __init__(self, config):
        global sbc
        self.printer = config.get_printer()
        self.gcode = self.printer.lookup_object("gcode")
        self.active = not own_notifier()
        if not self.active:
            return
        if sbc is None:
            sbc = Sbc()
            sbc.start()
        self.printer.register_event_handler("klippy:ready", self._handle_ready)

    def get_status(self, eventtime=None):
        return {"active": self.active}

    def _handle_ready(self):
        handlers = self.gcode.ready_gcode_handlers
        for _name, macro in self.printer.lookup_objects("gcode_macro"):
            alias = str(getattr(macro, "alias", None) or "").upper()
            original = handlers.get(alias)
            if original is None or getattr(original, "_oc_sbc_notifier", False):
                continue

            def wrapped(*args, _original=original, _alias=alias, **kwargs):
                result = _original(*args, **kwargs)
                sbc.report(_alias)
                return result

            wrapped._oc_sbc_notifier = True
            handlers[alias] = wrapped


def load_config(config):
    return OCSbcNotifier(config)
