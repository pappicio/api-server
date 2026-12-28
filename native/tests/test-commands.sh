#!/bin/sh
# OpenCreator commands: list, permissions, parameters, print guard (/api/oc-commands)
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d); PID=; MOCK_PID=; B=http://127.0.0.1:8765
trap 'kill $PID $MOCK_PID 2>/dev/null || true; rm -rf "$TMP"' EXIT INT TERM
fail() { echo "FAIL: $*"; exit 1; }
C="$TMP/base/startup/commands"; mkdir -p "$C" "$TMP/base/tunneled"
printf '#!/bin/sh\n' > "$TMP/base/tunneled/tunneled.sh"; chmod 644 "$TMP/base/tunneled/tunneled.sh"
for s in restart-gui.sh restart-wifi.sh support-zip.sh oc-switchscreen; do printf '#!/bin/sh\necho ran %s\n' $s > "$C/$s"; done
printf '#!/bin/sh\necho klipper restarted\n' > "$C/restart-klipper.sh"
printf '#!/bin/sh\nfor a in "$@"; do echo "arg=<$a>"; done; exit 4\n' > "$C/oc-update"
printf '#!/bin/sh\n# Turns the "light" on.\n# Really.\necho x\n# not this\necho "usage: new.sh [on | off]"; for a in "$@"; do echo "arg=<$a>"; done\n' > "$C/new.sh"
printf '#!/usr/bin/env python3\nimport sys\nprint("py", sys.argv[1:])\n' > "$C/tool.py"
ln -s /bin/ls "$C/link.sh"; mkdir "$C/folder"; printf 'x' > "$C/bad name.sh"
printf '{"remote_host": "x", "enabled_commands": ["tool.py"]}\n' > "$TMP/base/api-server.json"
python3 "$ROOT/native/tests/mock-moonraker.py" >/dev/null 2>&1 & MOCK_PID=$!
OC_MOONRAKER_HOST=127.0.0.1 OC_MOONRAKER_PORT=17125 OC_API_BASE_DIR="$TMP/base" OC_API_JOB_DIR="$TMP/job" \
"$ROOT/native/build/api-server-native" >"$TMP/server.log" 2>&1 & PID=$!
for _ in $(seq 1 50); do curl -fsS $B/api/status >/dev/null 2>&1 && curl -sS http://127.0.0.1:17125/ >/dev/null 2>&1 && break; sleep 0.1; done
list() { curl -fsS $B/api/oc-commands > "$TMP/list.json"; python3 - "$TMP/list.json" "$1" <<'PY' || fail "list: $1"
import json, sys
s = {x["name"]: x for x in json.load(open(sys.argv[1]))["commands"]}
assert list(s) == ["new.sh", "oc-update", "restart-gui.sh", "restart-klipper.sh", "restart-wifi.sh", "support-zip.sh", "tool.py", "restart-creator"], list(s)
assert s["new.sh"]["description"] == 'Turns the "light" on. Really.', s["new.sh"]
assert s["new.sh"]["usage"] == "new.sh [on | off]", s["new.sh"]
assert not s["new.sh"]["enabled"] and s["tool.py"]["enabled"] and s["restart-gui.sh"]["enabled"]
assert [p["value"] for p in s["oc-update"]["params"]] == (["", "all"] if sys.argv[2] == "soc" else ["", "--no-mcu"]) and s["restart-gui.sh"]["free"] is None
off = {n for n, x in s.items() if not x["available"]}
assert off == (set() if sys.argv[2] == "soc" else {"restart-klipper.sh", "support-zip.sh"}), off
PY
}
run() { curl -sS -X POST -H 'X-OC-Update: 1' $B/api/oc-commands/run --data "$1"; }
end() { for _ in $(seq 1 50); do J=$(curl -s $B/api/plugin-job); printf '%s' "$J" | grep -q '"running":false' && return 0; sleep 0.1; done; fail "job end"; }
list soc
echo "PASS list"
[ "$(curl -sS -o /dev/null -w '%{http_code}' -X POST $B/api/oc-commands/run --data '{"name":"restart-gui.sh"}')" = 403 ] || fail "header guard"
run '{"name":"new.sh"}' | grep -q 'not enabled' || fail "unknown script is off"
for n in ../commands/new.sh oc-switchscreen link.sh folder nope.sh 'bad name.sh' ''; do run "{\"name\":\"$n\"}" | grep -q 'not found' || fail "name: $n"; done
run '{"name":"restart-gui.sh","args":"x"}' | grep -q 'no parameters' || fail "parameters refused"
for a in 'a;reboot' '$(reboot)' "a'b" 'a|b' 'a>b' '*' 'a\nb' '`x`' 'a&b'; do run "{\"name\":\"oc-update\",\"args\":\"$a\"}" | grep -q 'not allowed' || fail "injection: $a"; done
run "{\"name\":\"oc-update\",\"args\":\"$(printf '%0300d' 0)\"}" | grep -q 'too long' || fail "long parameters"
echo "PASS refusals"
run '{"name":"oc-update","args":" abc123  --x=1 "}' | grep -q '"success":true' || fail "run"
end; printf '%s' "$J" | grep -q 'arg=<abc123>.*arg=<--x=1>' || fail "args: $J"
printf '%s' "$J" | grep -q '"exit_code":4' || fail "exit code"; printf '%s' "$J" | grep -q '"job":"command oc-update"' || fail "meta"
run '{"name":"tool.py","args":"one two"}' | grep -q '"success":true' || fail "python script"
end; printf '%s' "$J" | grep -q "py \['one', 'two'\]" || fail "python output: $J"
printf '{"enabled_commands": [\n "tool.py",\n "new.sh"]}\n' > "$TMP/base/api-server.json"
run '{"name":"new.sh","args":"on"}' | grep -q '"success":true' || fail "enabled script"
end; printf '%s' "$J" | grep -q 'arg=<on>' || fail "enabled output"
echo "PASS run"
curl -fsS -X POST http://127.0.0.1:17125/test/printing
for n in restart-klipper.sh oc-update new.sh restart-creator; do run "{\"name\":\"$n\"}" | grep -q 'is printing' || fail "print guard: $n"; done
run '{"name":"restart-gui.sh"}' | grep -q '"success":true' || fail "gui while printing"; end
curl -fsS -X POST http://127.0.0.1:17125/test/idle; curl -fsS -X POST http://127.0.0.1:17125/test/gcode
run '{"name":"oc-update"}' | grep -q 'Klipper is busy' || fail "busy guard"
run '{"name":"restart-klipper.sh"}' | grep -q '"success":true' || fail "restart of a busy Klipper"; end
curl -fsS -X POST http://127.0.0.1:17125/test/unavailable
run '{"name":"restart-klipper.sh"}' | grep -q 'need_force' || fail "unknown state"
run '{"name":"restart-klipper.sh","force":"1"}' | grep -q '"success":true' || fail "forced"; end
curl -fsS -X POST http://127.0.0.1:17125/test/idle
run '{"name":"restart-creator"}' | grep -q '"success":true' || fail "restart of the Creator"
end; printf '%s' "$J" | grep -q 'restarts in 3 seconds' || fail "restart output"
echo "PASS print guard"
run '{"name":"oc-update","args":"--no-mcu"}' | grep -q '"success":true' || fail "update in soc"; end
printf '%s' "$J" | grep -q 'arg=<--no-mcu>' || fail "soc: the updater of soc"
chmod 755 "$TMP/base/tunneled/tunneled.sh"
printf '#!/bin/sh\necho "tunneled updater [$*]"\n' > "$TMP/base/tunneled/oc-tunneled"
printf '{"enabled_commands": ["tool.py"]}\n' > "$TMP/base/api-server.json"; list tunneled
run '{"name":"restart-klipper.sh"}' | grep -q 'Not available' || fail "tunneled"
run '{"name":"restart-gui.sh"}' | grep -q '"success":true' || fail "gui in tunneled"; end
run '{"name":"oc-update","args":"--no-mcu","force":"1"}' | grep -q '"success":true' || fail "update in tunneled"
end; printf '%s' "$J" | grep -q 'tunneled updater \[--no-mcu\]' || fail "tunneled updater: $J"
run '{"name":"oc-update","args":"all"}' | grep -q 'Unknown parameter' || fail "parameter of soc"
echo "PASS tunneled"
echo "ALL COMMAND TESTS PASSED"
