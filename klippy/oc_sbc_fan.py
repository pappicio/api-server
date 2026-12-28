# API Server - in SoC mode, the temperature of the SBC with the RPM and % of its fan, in the temperature panel of this printer.
#
# The values come over the bridge from oc-tunneled-opi-pwm-fan, the fan plugin of the SBC, which has the same sensor there
# (klippy/oc_opi_fan.py) for the tunneled mode. Nothing is shown if that plugin never sent anything, or if the config already
# has such a sensor. Read only: it never stops Klipper, whatever the files contain.
import logging
import os
import time

DATA = os.path.join(os.environ.get("OC_ROOT", "/usr/data/opencreator"), "bridge", "data")
NAME = "OrangePi3W"
PERIOD = 1.0
MAX_AGE = 300.0             # older values are not shown: the SBC or the fan plugin is off
FORGET_AGE = 30 * 86400.0   # nothing for a month: the fan plugin is gone
CLOCK_SET = 1735689600.0    # 2025: before it, the clock of the printer was not set yet and an age means nothing


def read_value(name):
    """Thousandths in the file -> value, None if missing, wrong or old."""
    path = os.path.join(DATA, name)
    try:
        if time.time() - os.path.getmtime(path) > MAX_AGE:
            return None
        with open(path) as f:
            value = float(f.read(64)) / 1000.0
        return value if -1e6 < value < 1e6 else None
    except (OSError, ValueError):
        return None


def has_fan():
    try:
        written = os.path.getmtime(os.path.join(DATA, "sbc_fan_pwm"))
    except OSError:
        return False
    return written < CLOCK_SET or time.time() - written < FORGET_AGE


class SbcFan:
    def __init__(self, config):
        self.printer = config.get_printer()
        self.reactor = self.printer.get_reactor()
        self.temp = 0.0
        self.rpm = self.speed = None
        self.measured_min = 99999999.0
        self.measured_max = 0.0
        # shown as a normal temperature_sensor, so every interface finds it; the other name is the one on the SBC, that the
        # page of the touchscreen follows
        full_name = "temperature_sensor " + NAME
        self.printer.add_object(full_name, self)
        self.printer.add_object("oc_opi_fan " + NAME, self)
        self.printer.load_object(config, "heaters").available_sensors.append(full_name)
        if self.printer.get_start_args().get("debugoutput") is None:
            self.timer = self.reactor.register_timer(self._update)
            self.printer.register_event_handler("klippy:connect", self._connect)

    def _connect(self):
        self.reactor.update_timer(self.timer, self.reactor.NOW)

    def _update(self, eventtime):
        temp = read_value("sbc_temp")
        self.temp = temp or 0.0
        if temp:
            self.measured_min = min(self.measured_min, temp)
            self.measured_max = max(self.measured_max, temp)
        self.rpm = read_value("sbc_fan_rpm")
        pwm = read_value("sbc_fan_pwm")
        self.speed = None if pwm is None else max(0.0, min(1.0, pwm / 100.0))
        return eventtime + PERIOD

    def get_temp(self, eventtime):
        return self.temp, 0.0

    def stats(self, eventtime):
        return False, "%s: temp=%.1f fan_rpm=%d" % (NAME, self.temp, self.rpm or 0)

    def is_adc_faulty(self):
        return False

    def get_status(self, eventtime):
        return {
            "temperature": round(self.temp, 2),
            "measured_min_temp": round(self.measured_min, 2),
            "measured_max_temp": round(self.measured_max, 2),
            "rpm": self.rpm,
            "speed": self.speed,
        }


class Nothing:
    def get_status(self, eventtime=None):
        return {}


def load_config(config):
    # the sensor of a plugin or of the user comes first: two with one name would stop Klipper
    if not has_fan() or any(config.has_section(kind + " " + NAME) for kind in ("oc_opi_fan", "temperature_sensor")):
        logging.info("OC SBC fan: nothing to show")
        return Nothing()
    return SbcFan(config)
