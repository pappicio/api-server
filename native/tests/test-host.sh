#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
PID=
MOCK_PID=
SBC_PID=
cleanup() { [ -z "$PID" ] || { kill "$PID" 2>/dev/null || true; wait "$PID" 2>/dev/null || true; }; [ -z "$MOCK_PID" ] || { kill "$MOCK_PID" 2>/dev/null || true; wait "$MOCK_PID" 2>/dev/null || true; }; [ -z "$SBC_PID" ] || { kill "$SBC_PID" 2>/dev/null || true; wait "$SBC_PID" 2>/dev/null || true; }; rm -rf "$TMP"; }
trap cleanup EXIT INT TERM
mkdir -p "$TMP/base/tunneled" "$TMP/config" "$TMP/frontend" "$TMP/firmwareRes/config" "$TMP/plugins/api-server"
printf '#!/bin/sh\n' > "$TMP/base/tunneled/tunneled.sh"
chmod 644 "$TMP/base/tunneled/tunneled.sh"
printf 'helix\n' > "$TMP/base/screen"
printf '<html>native dashboard</html>' > "$TMP/frontend/index.html"
printf '{"id":"api-server","name":"API Server","version":"1.0","open_link":"example.local:8080"}' > "$TMP/plugins/api-server/opencreator-plugin.json"
printf '{"plugins":[{"id":"api-server","name":"API Server","url":"https://github.com/example/api-server","description":"API service","author":"Test","official":true},{"id":"extra-plugin","name":"Extra Plugin","url":"https://github.com/example/extra"}]}' > "$TMP/plugin-catalog.json"
printf '#!/bin/sh\nprintf "api-server 1.0 enabled\\n"\n' > "$TMP/oc-plugin"
chmod +x "$TMP/oc-plugin"
printf '#!/bin/sh\nprintf "%%s\\t127.0.0.1\\n" "$2"\n' > "$TMP/avahi-resolve"
chmod +x "$TMP/avahi-resolve"
printf 'mesh-data\n' > "$TMP/firmwareRes/config/levelData"
printf '{ /* comment */ "ok": true, "label": "/* keep */" }\n' > "$TMP/config/general.json"
printf '{ broken json ' > "$TMP/config/total.json"
printf '{"steps": 1}' > "$TMP/config/extruder.json"
printf '{"offset": 0.2}' > "$TMP/config/zoffset.json"
printf '{"sync_firmware_res": true}' > "$TMP/base/api-server.json"
mkdir -p "$TMP/base/klipper/config"
printf 'Total: 10\nT0: 1\nT1: 2\nT2: 3\nT3: 4\n' > "$TMP/base/klipper/config/toolchanges.txt"
printf 'nozzle_seconds_t0 = 1\nnozzle_seconds_t1 = 2\nnozzle_seconds_t2 = 3 # preserve-me\nnozzle_seconds_t3 = 4\n' > "$TMP/base/klipper/config/c5_misc_variables.cfg"
python3 "$ROOT/native/tests/mock-moonraker.py" >/dev/null 2>&1 & MOCK_PID=$!
python3 "$ROOT/native/tests/mock-sbc.py" >/dev/null 2>&1 & SBC_PID=$!
for _ in $(seq 1 50); do if curl -sS http://127.0.0.1:17125/ >/dev/null 2>&1; then break; fi; sleep 0.1; done
for _ in $(seq 1 50); do if curl -sS http://127.0.0.1:17126/api/status >/dev/null 2>&1; then break; fi; sleep 0.1; done
mkdir -p "$TMP/usb/1-1"; echo 1d6b >"$TMP/usb/1-1/idVendor"; echo 0104 >"$TMP/usb/1-1/idProduct"; echo c5-tunnel >"$TMP/usb/1-1/manufacturer"
export OC_USB_DEVICES="$TMP/usb" OC_MEM_KB=506000
OC_MOONRAKER_HOST=127.0.0.1 OC_RADXA_HOST=printer-sbc.local OC_AVAHI_RESOLVER="$TMP/avahi-resolve" OC_RADXA_PORT=17126 OC_MOONRAKER_PORT=17125 OC_API_TOOLCHANGES_FILE="$TMP/base/klipper/config/toolchanges.txt" OC_API_NOZZLE_FILE="$TMP/base/klipper/config/c5_misc_variables.cfg" OC_API_BASE_DIR="$TMP/base" OC_API_CONFIG_DIR="$TMP/config" OC_API_DASHBOARD_DIR="$TMP/frontend" OC_API_PLUGIN_DIR="$TMP/plugins" OC_API_PLUGIN_CATALOG="$TMP/plugin-catalog.json" OC_API_PLUGIN_MANAGER="$TMP/oc-plugin" OC_API_RADXA_TEMP_FILE="$TMP/base/tmp/radxa_soc_temp" "$ROOT/native/build/api-server-native" >"$TMP/server.log" 2>&1 & PID=$!
for _ in $(seq 1 50); do
    if curl -fsS http://127.0.0.1:8765/api/status >/dev/null 2>&1; then break; fi
    sleep 0.1
done
[ "$(curl -fsS http://127.0.0.1:8765/api/status)" = '{"mode":"soc","screen":"helix","usb_sbc":true,"small_memory":false,"helix":false}' ]
[ "$(curl -fsS http://127.0.0.1:8765/status)" = 'off' ]
curl -fsS http://127.0.0.1:8765/api/commands | grep -q '"grumpy"'
curl -fsS http://127.0.0.1:8765/ | grep -q 'native dashboard'
curl -fsS http://127.0.0.1:8765/api/printer/info | grep -q '"backend":"native-c"'
mkdir -p "$TMP/base/tmp"
curl -fsS -X POST http://127.0.0.1:8765/api/pitemp --data '42000' | grep -q '"temperature":42000'
[ "$(cat "$TMP/base/tmp/radxa_soc_temp")" = 42000 ]
[ "$(curl -sS -o "$TMP/pitemp-invalid" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/pitemp --data '0')" = 400 ]
curl -fsS http://127.0.0.1:8765/api/dashboard > "$TMP/dashboard.json"
python3 - "$TMP/dashboard.json" <<'PYDASH'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f: data=json.load(f)
assert data["soc"]["mode"] == "soc"
assert data["printer"]["connected"] is True
assert data["printer"]["print"]["state"] == "idle"
assert data["printer"]["print"]["progress"] == 0.25
assert data["temperatures"]["mainboard"]["temperature"] == 35.1
assert data["temperatures"]["nozzle"]["temperature"] == 205.3
assert data["mcus"]["mcu"]["chip"] == "stm32f446xx"
assert data["mcus"]["mcu eboard"]["connected"] is False
PYDASH
curl -fsS http://127.0.0.1:8765/api/external-host | grep -q '"configured":true'
curl -fsS http://127.0.0.1:8765/api/plugins > "$TMP/plugins.json"
python3 - "$TMP/plugins.json" <<'PYPLUG'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f: data=json.load(f)
assert data["success"] is True
assert data["plugins"][0]["id"] == "api-server"
assert data["plugins"][0]["open_link"] == "http://example.local:8080"
assert data["available"][0]["id"] == "extra-plugin"
PYPLUG
curl -fsS http://127.0.0.1:8765/api/plugins/report > "$TMP/plugin-report.json"
python3 - "$TMP/plugin-report.json" <<'PYREPORT'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f: data=json.load(f)
assert data["success"] is True and data["checked"] is False
assert data["plugins"][0]["id"] == "api-server"
assert data["plugins"][0]["state"] == "enabled"
PYREPORT
curl -fsS -X POST http://127.0.0.1:8765/api/plugins/api-server/check-updates | grep -q '"status":"not_trackable"'
[ "$(curl -sS -o "$TMP/plugin-invalid" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/plugins/bad%2Fid/check-updates)" = 400 ]
curl -fsS http://127.0.0.1:8765/api/calibration/bed_mesh | grep -q 'mesh-data'
curl -fsS http://127.0.0.1:8765/api/config/general | grep -Fq '"/* keep */"'
[ "$(curl -sS -o "$TMP/invalid" -w '%{http_code}' http://127.0.0.1:8765/api/config/total)" = 500 ]
[ "$(curl -sS -o "$TMP/unknown" -w '%{http_code}' http://127.0.0.1:8765/api/config/notallowed)" = 404 ]
curl -fsS http://127.0.0.1:8765/api/native/print-state | grep -q '"switch_allowed":true'
curl -fsS -X POST http://127.0.0.1:17125/state/paused >/dev/null
curl -fsS http://127.0.0.1:8765/api/native/print-state | grep -q '"paused":true,"switch_allowed":false'
curl -fsS -X POST http://127.0.0.1:17125/state/unavailable >/dev/null
[ "$(curl -sS -o "$TMP/state-unavailable" -w '%{http_code}' http://127.0.0.1:8765/api/native/print-state)" = 503 ]
curl -fsS -X POST http://127.0.0.1:17125/state/idle >/dev/null
chmod 755 "$TMP/base/tunneled/tunneled.sh"
curl -fsS http://127.0.0.1:8765/api/calibration/extruder | grep -q '"steps": 1'
curl -fsS http://127.0.0.1:8765/api/calibration/zoffset | grep -q '"offset": 0.2'
curl -fsS -X POST http://127.0.0.1:8765/api/screen/grumpy | grep -q '"screen":"grumpy"'
[ "$(cat "$TMP/base/screen")" = grumpy ]
curl -fsS -X POST http://127.0.0.1:8765/api/screen/helix | grep -q '"screen":"helix"'
[ "$(cat "$TMP/base/screen")" = helix ]
curl -fsS -X POST http://127.0.0.1:8765/api/screen/happy | grep -q '"screen":"happy"'
[ "$(cat "$TMP/base/screen")" = happy ]
curl -fsS http://127.0.0.1:8765/api/commands | grep -q '"happy"'
[ "$(curl -sS -o /dev/null -w '%{http_code}' -X POST http://127.0.0.1:8765/api/screen/other)" = 404 ]
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/toolchanges | grep -q '"success":true'
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/nozzle_hours | grep -q '"success":true'
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/extruder | grep -q '"success":true'
curl -fsS -X POST http://127.0.0.1:17126/test/set-firmware -H 'Content-Type: application/json' -d '{"filename":"extruder.json","data":"{\"remote\":3}"}' >/dev/null
chmod 755 "$TMP/base/tunneled/tunneled.sh"
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/extruder | grep -q '"success":true'
grep -q '"remote":3' "$TMP/config/extruder.json"
curl -fsS -X POST http://127.0.0.1:17126/test/set-nozzle >/dev/null
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/nozzle_hours | grep -q '"success":true'
grep -q 'nozzle_seconds_t0 = 11' "$TMP/base/klipper/config/c5_misc_variables.cfg"
grep -q 'nozzle_seconds_t2 = 33 # preserve-me' "$TMP/base/klipper/config/c5_misc_variables.cfg"
curl -fsS -X POST http://127.0.0.1:17126/test/set-invalid-tool >/dev/null
[ "$(curl -sS -o "$TMP/tool-invalid" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/synchronization/toolchanges)" = 500 ]
grep -q 'Total: 10' "$TMP/base/klipper/config/toolchanges.txt"
curl -fsS -X POST http://127.0.0.1:17126/test/set-tool >/dev/null
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/toolchanges | grep -q '"success":true'
chmod 644 "$TMP/base/tunneled/tunneled.sh"
curl -fsS http://127.0.0.1:8765/api/synchronization > "$TMP/synchronization.json"
python3 - "$TMP/synchronization.json" <<'PYJSON'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f: data=json.load(f)
assert data["success"] is True
assert data["creator"]["toolchanges"].startswith("Total:")
assert data["external_host"]["available"] is True
assert data["external_host"]["nozzle_hours"]["nozzle_seconds_t0"] == 11
assert data["creator"]["firmware_res"]["files"]["extruder.json"]["exists"] is True
assert data["firmware_res"]["files"]["extruder.json"]["exists"] is True
PYJSON
chmod 755 "$TMP/base/tunneled/tunneled.sh"
curl -fsS -X POST http://127.0.0.1:17125/state/unavailable >/dev/null
# zsafe: tunneled -> soc copies the SBC flag to the Creator
rm -f "$TMP/base/klipper/config/zsafe_last_z.json"
curl -fsS -X POST http://127.0.0.1:17126/test/set-zsafe -d '{"z": 245.0}' >/dev/null
[ "$(curl -sS -o "$TMP/mode-unavailable" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/mode/soc)" = 200 ]
grep -q 'Mode changed to soc' "$TMP/mode-unavailable"
[ ! -x "$TMP/base/tunneled/tunneled.sh" ]
grep -q '"z": 245.0' "$TMP/base/klipper/config/zsafe_last_z.json"
# zsafe: soc -> tunneled with no Creator flag deletes the SBC one
rm -f "$TMP/base/klipper/config/zsafe_last_z.json"
curl -fsS -X POST http://127.0.0.1:17125/state/idle >/dev/null
[ "$(curl -sS -o "$TMP/mode-tunneled" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/mode/tunneled)" = 200 ]
[ "$(curl -fsS http://127.0.0.1:17126/test/zsafe)" = none ]
# zsafe: soc -> tunneled with a Creator flag copies it to the SBC
chmod 644 "$TMP/base/tunneled/tunneled.sh"
printf '{"z": 250.5}' > "$TMP/base/klipper/config/zsafe_last_z.json"
[ "$(curl -sS -o "$TMP/mode-tunneled2" -w %{http_code} -X POST http://127.0.0.1:8765/api/mode/tunneled)" = 200 ]
[ "$(curl -fsS http://127.0.0.1:17126/test/zsafe)" = '{"z": 250.5}' ]
curl -fsS -X POST http://127.0.0.1:17125/state/unavailable >/dev/null
curl -fsS -X POST http://127.0.0.1:17125/state/idle >/dev/null
chmod 755 "$TMP/base/tunneled/tunneled.sh"
curl -fsS -X POST http://127.0.0.1:17125/state/malformed >/dev/null
[ "$(curl -sS -o "$TMP/mode-malformed" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/mode/soc)" = 409 ]
grep -q 'response is invalid' "$TMP/mode-malformed"
curl -fsS -X POST http://127.0.0.1:17125/state/idle >/dev/null
curl -fsS -X POST http://127.0.0.1:17125/state/printing >/dev/null
[ "$(curl -sS -o "$TMP/mode-blocked" -w '%{http_code}' -X POST http://127.0.0.1:8765/api/mode/soc)" = 409 ]
grep -q "printer state is 'printing'" "$TMP/mode-blocked"
[ "$(curl -sS -o "$TMP/go-blocked" -w '%{http_code}' -H 'Referer: http://127.0.0.1:8765/dashboard.js?view=plugins' http://127.0.0.1:8765/go_soc)" = 200 ]
grep -q 'http://127.0.0.1:8765/dashboard.js?view=plugins' "$TMP/go-blocked"
grep -q '5000' "$TMP/go-blocked"
[ -x "$TMP/base/tunneled/tunneled.sh" ]

# newest wins regardless of mode: in SoC a higher SBC Total is pulled, not overwritten
chmod 644 "$TMP/base/tunneled/tunneled.sh"
curl -fsS -X POST http://127.0.0.1:17125/state/idle >/dev/null
curl -fsS -X POST http://127.0.0.1:17126/test/set-tool-high >/dev/null
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/toolchanges | grep -q '"success":true'
grep -q 'Total: 20' "$TMP/base/klipper/config/toolchanges.txt"
# nozzle hours: per-tool maximum on both sides
curl -fsS -X POST http://127.0.0.1:17126/test/set-nozzle-mixed >/dev/null
curl -fsS -X POST http://127.0.0.1:8765/api/synchronization/nozzle_hours | grep -q '"success":true'
grep -q 'nozzle_seconds_t0 = 900' "$TMP/base/klipper/config/c5_misc_variables.cfg"
grep -q 'nozzle_seconds_t1 = 22' "$TMP/base/klipper/config/c5_misc_variables.cfg"
curl -fsS http://127.0.0.1:17126/test/nozzle | grep -q '"nozzle_seconds_t1": 22'
echo 'PASS: dashboard, plugins, APIs, mode safety, bidirectional sync, firmwareRes and zsafe tests'
