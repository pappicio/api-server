import os

PATH = "/tmp/radxa_soc_temp"

class RadxaTemp:
    def __init__(self, config):
        self.server = config.get_server()
        try:
            if not os.path.isfile(PATH) or os.path.getsize(PATH) == 0:
                with open(PATH, "w") as f:
                    f.write("00000\n")
                os.chmod(PATH, 0o666)
        except OSError as e:
            self.server.add_warning("radxa_temp: %s" % e)
        self.server.get_event_loop().delay_callback(30., self._check)

    def _check(self):
        try:
            with open(PATH) as f:
                value = int(f.read().strip())
        except (OSError, ValueError):
            value = 0
        if value <= 0:
            self.server.add_warning(
                "Radxa: nessuna temperatura ricevuta. Controlla la Radxa; "
                "se Klipper e' in errore fai RESTART.")

def load_component(config):
    return RadxaTemp(config)
