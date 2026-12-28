"""The Klipper config as oc-plugin links it, read by the real Kalico: python3 test_klipper_config.py <kalico folder>"""
import glob, os, shutil, subprocess, sys, tempfile
sys.path.insert(0, sys.argv[1])
from klippy import configfile
here = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
R = os.path.join(tempfile.mkdtemp(), "opencreator"); C = R + "/klipper/config"; P = R + "/plugins/api-server"
os.makedirs(C + "/plugins"); os.makedirs(C + "/notifier"); shutil.copytree(here + "/config", P + "/config")
sh = [["sh", here + "/scripts/klipper-sections.sh", w] for w in ("install", "remove")]; env = dict(os.environ, OC_KLIPPER_CONFIG=C)
def script(n): return subprocess.run(sh[n], env=env, stdout=subprocess.PIPE, universal_newlines=True, check=True).stdout
os.mkdir(C + "/api-server"); retired = C + "/api-server/retired.cfg"
with open(retired, "w") as h: h.write("# Written by the API Server\n[gone]\n")
wrote = script(0).count("sections:") == 3 and not os.path.exists(retired) and script(0) == "" and not any(n.startswith(".") for n in os.listdir(C + "/api-server"))
for f in glob.glob(P + "/config/*.cfg") + glob.glob(C + "/api-server/*.cfg"):
    with open(f) as h: text = h.read()
    with open(f, "w") as h: h.write(text.replace("/usr/data/opencreator", R))
os.symlink(P + "/config/api-server.cfg", C + "/plugins/api-server.cfg")
with open(C + "/printer.cfg", "w") as h: h.write("[include plugins/*.cfg]\n")
class Printer:
    ready_gcode_handlers = {"SAVE_CONFIG": None}
    start = {"config_file": C + "/printer.cfg"}
    def get_start_args(self): return self.start
    def lookup_object(self, *a): return self
    def register_command(self, *a, **k): pass
    def register_event_handler(self, *a): pass
def sections(): return sorted(s.get_name() for s in configfile.PrinterConfig(Printer()).read_main_config().get_prefix_sections("") if not s.get_name().startswith("include "))
first = sections()
with open(C + "/notifier/notifier.cfg", "w") as h: h.write("[gcode_macro HELLO]\ngcode: M117 hi\n")
second = sections()
with open(C + "/api-server/some-plugin.cfg", "w") as h: h.write("[gcode_macro ADDED]\ngcode: M117 hi\n")
third = sections()
script(1); left = os.listdir(C + "/api-server"); os.remove(P + "/config/api-server.cfg"); os.remove(C + "/plugins/api-server.cfg")
disabled = sections()
ok = wrote and left == ["some-plugin.cfg"] and disabled == [] and third == sorted(["gcode_macro ADDED"] + second) and first == ["gcode_macro TUNNELED_MODE", "gcode_shell_command oc_tunneled_mode", "oc_sbc_fan", "oc_sbc_notifier"] and second == sorted(["gcode_macro HELLO"] + first)
print("PASS" if ok else "FAIL", first, second, third, wrote, left, disabled); sys.exit(not ok)
