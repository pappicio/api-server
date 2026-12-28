"""klippy/oc_sbc_fan.py inside the real Kalico, without a printer: python3 test_sbc_fan.py <kalico folder, with the module in klippy/extras>"""
import os, sys, tempfile, time
root = tempfile.mkdtemp(); data = root + "/bridge/data"; os.makedirs(data); os.environ["OC_ROOT"] = root
sys.path.insert(0, sys.argv[1])
from klippy import configfile, reactor
from klippy.printer import Printer

bad = 0
def check(what, ok):
    global bad
    bad += not ok; print("PASS" if ok else "FAIL", what)
def put(name, value, age=0):
    p = data + "/" + name
    with open(p, "w") as f: f.write(value)
    os.utime(p, (time.time() - age,) * 2)
def start(extra=""):
    cfg = root + "/printer.cfg"
    with open(cfg, "w") as f: f.write("[oc_sbc_fan]\n" + extra)
    r = reactor.Reactor()
    p = Printer(r, None, {"config_file": cfg, "software_version": "t", "cpu_info": "", "start_args": [], "gcode_fd": os.open("/dev/zero", os.O_RDONLY), "apiserver": None})
    pc = p.objects["configfile"] = configfile.PrinterConfig(p)
    config = pc.read_main_config(); p._load_modules(config); p.load_object(config, "danger_options")
    for s in config.get_prefix_sections(""): p.load_object(config, s.get_name(), None)
    return p
shown = lambda p: "temperature_sensor OrangePi3W" in getattr(p.lookup_object("heaters", None), "available_sensors", [])

p = start(); check("no fan plugin: nothing", not shown(p) and p.lookup_object("oc_sbc_fan").get_status(0) == {})
put("sbc_fan_pwm", "45000"); put("sbc_fan_rpm", "1019000"); put("sbc_temp", "45200")
p = start(); s = p.lookup_object("temperature_sensor OrangePi3W"); s._update(0.)
got = s.get_status(0.)
check("temperature, rpm and %%: %s" % got, shown(p) and (got["temperature"], got["rpm"], got["speed"]) == (45.2, 1019.0, 0.45))
check("also by the name that the touchscreen follows", p.lookup_object("oc_opi_fan OrangePi3W") is s and s.stats(0.)[0] is False)
put("sbc_fan_rpm", "1019000", 400); put("sbc_temp", "junk"); s._update(0.); got = s.get_status(0.)
check("old or wrong values are not shown", got["rpm"] is None and got["temperature"] == 0.0)
put("sbc_fan_pwm", "45000", 40 * 86400); check("fan plugin gone for a month: nothing", not shown(start()))
os.utime(data + "/sbc_fan_pwm", (1000, 1000)); check("written before the clock was set: shown", shown(start()))
put("sbc_fan_pwm", "45000")
p = start("[oc_opi_fan OrangePi3W]\n"); check("the old small plugin comes first, Klipper starts", shown(p) and type(p.lookup_object("oc_opi_fan OrangePi3W")).__name__ == "OpiFan")
print("ALL OK" if not bad else "%d FAILED" % bad); sys.exit(bool(bad))
