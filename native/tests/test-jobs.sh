#!/bin/sh
# Plugin jobs (terminal, answers, Ctrl+C) and service states, on the host.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
PID=; MOCK_PID=
cleanup() { for p in $PID $MOCK_PID; do kill "$p" 2>/dev/null || true; done; for p in $(cat "$TMP"/svc.pid 2>/dev/null); do kill "$p" 2>/dev/null || true; done; rm -rf "$TMP"; }
trap cleanup EXIT INT TERM
fail() { echo "FAIL: $*"; echo "--- job:"; curl -s http://127.0.0.1:8765/api/plugin-job; echo; exit 1; }
B=http://127.0.0.1:8765
mkdir -p "$TMP/base/tunneled" "$TMP/plugins/demo/.git" "$TMP/plugins/.run" "$TMP/logs" "$TMP/frontend"
printf '#!/bin/sh\n' > "$TMP/base/tunneled/tunneled.sh"; chmod 644 "$TMP/base/tunneled/tunneled.sh"
printf 'helix\n' > "$TMP/base/screen"
printf '{"plugins":[]}' > "$TMP/catalog.json"
printf '{"id":"demo","name":"Demo","version":"1","startup":[{"name":"ok","exec":"a.sh"},{"name":"bad","exec":"b.sh"},{"name":"off","exec":"c.sh"},{"name":"boot","exec":"d.sh","type":"once"}]}' > "$TMP/plugins/demo/opencreator-plugin.json"
# fake oc-plugin: asks a question and a password, like an install.sh would
cat > "$TMP/oc-plugin" <<'EOF'
#!/bin/sh
case "$1" in
list) echo "demo 1 enabled" ;;
update|install)
    echo "action $1 $2"
    printf 'SBC host [opencreatorsbc.local]: '; read host
    printf 'Password: '; stty -echo 2>/dev/null; read pw; stty echo 2>/dev/null; echo
    echo "host=${host:-default} pwlen=${#pw}"
    [ "$2" = slow ] && sleep 30
    [ "$2" = daemon ] && { sleep 60 & }      # a service started by oc-plugin that keeps the terminal
    exit 3 ;;
esac
EOF
chmod +x "$TMP/oc-plugin"
# two running startup items with oc-plugin's marker, one crashing
for n in ok bad; do sh -c 'sleep 60' "oc-plugin:demo:$n" & echo $! >> "$TMP/svc.pid"; echo $! > "$TMP/plugins/.run/demo.$n.pid"; done
printf '=== x starting: a.sh\nhello\n' > "$TMP/logs/oc-plugin-demo-ok.log"
printf '=== x starting: b.sh\nTraceback: boom\n=== y exited (1), starting again in 5 s\n' > "$TMP/logs/oc-plugin-demo-bad.log"
python3 "$ROOT/native/tests/mock-moonraker.py" >/dev/null 2>&1 & MOCK_PID=$!
for _ in $(seq 1 50); do curl -sS http://127.0.0.1:17125/ >/dev/null 2>&1 && break; sleep 0.1; done
# the SSH accounts of the "Creator": administrators and a normal user
H=$(openssl passwd -6 pw); H2=$(openssl passwd -1 'pà"\w')
printf 'opencreator:x:0:0::/:/bin/sh\nadm:x:0:0::/:/bin/sh\npi:x:1000:1000::/:/bin/sh\nlocked:x:0:0::/:/bin/sh\nnologin:x:0:0::/:/sbin/nologin\n' > "$TMP/passwd"
printf 'opencreator:%s:1::::::\nadm:%s:1::::::\npi:%s:1::::::\nlocked:!:1::::::\nnologin:%s:1::::::\n' "$H" "$H2" "$H" "$H" > "$TMP/shadow"
export OC_API_PASSWD_FILE="$TMP/passwd" OC_API_SHADOW_FILE="$TMP/shadow"
start_server() {
OC_MOONRAKER_HOST=127.0.0.1 OC_MOONRAKER_PORT=17125 OC_API_BASE_DIR="$TMP/base" OC_API_DASHBOARD_DIR="$TMP/frontend" \
OC_API_PLUGIN_DIR="$TMP/plugins" OC_API_PLUGIN_CATALOG="$TMP/catalog.json" OC_API_PLUGIN_MANAGER="$TMP/oc-plugin" \
OC_API_PLUGIN_LOGS="$TMP/logs" OC_API_JOB_DIR="$TMP/job" OC_API_GIT=/bin/true \
"$ROOT/native/build/api-server-native" >"$TMP/server.log" 2>&1 & PID=$!
for _ in $(seq 1 50); do curl -fsS $B/api/status >/dev/null 2>&1 && break; sleep 0.1; done
}
start_server

# service states
curl -fsS $B/api/plugins/report > "$TMP/report.json"
python3 - "$TMP/report.json" <<'PY' || fail "service states"
import json, sys
p = [x for x in json.load(open(sys.argv[1]))["plugins"] if x["id"] == "demo"][0]
s = {x["name"]: x for x in p["services"]}
assert set(s) == {"ok", "bad", "off"}, s          # "once" items are not watched
assert s["ok"]["state"] == "running", s
assert s["bad"]["state"] == "crashing" and "boom" in s["bad"]["detail"], s
assert s["off"]["state"] == "stopped", s
PY
echo "PASS services"

raw() { curl -sS -X POST -H 'X-OC-Update: 1' "$B$1" --data "$2"; }
post() { case "$1$2" in /api/plugin-job*'"action":"update"'*|/api/plugin-job*'"action":"force-update"'*) raw "$1" "$2" ;; /api/plugin-job*) raw "$1" "${2%\}},\"user\":\"opencreator\",\"password\":\"pw\"}" ;; *) raw "$1" "$2" ;; esac; }
[ "$(curl -sS -o /dev/null -w '%{http_code}' -X POST $B/api/plugin-job --data '{"action":"update","id":"demo"}')" = 403 ] || fail "header guard"
post /api/plugin-job '{"action":"update","id":"../x"}' | grep -q 'Invalid plugin ID' || fail "id check"
post /api/plugin-job '{"action":"install-url","url":"https://x.com/a b"}' | grep -q 'git URL' || fail "url check"
post /api/plugin-job '{"action":"install-url","url":"https://x.com/a'"'"';reboot"}' | grep -q 'git URL' || fail "url quote"
post /api/plugin-job '{"action":"update","id":"nope"}' | grep -q 'not installed' || fail "missing plugin"
post /api/plugin-job '{"action":"remove","id":"nope"}' | grep -q 'not installed' || fail "remove: missing plugin"
post /api/plugin-job '{"action":"remove","id":"../x"}' | grep -q 'Invalid' || fail "remove: bad id"
echo "PASS validation"

D='"action":"remove","id":"demo"'
raw /api/plugin-job "{$D}" | grep -q '"need_login":true.*Password required' || fail "no password"
raw /api/plugin-job "{$D,\"user\":\"opencreator\",\"password\":\"no\"}" | grep -q 'Wrong user or password' || fail "wrong password"
raw /api/plugin-job "{$D,\"user\":\"pi\",\"password\":\"pw\"}" | grep -q 'not an administrator' || fail "not an administrator"
raw /api/plugin-job "{$D,\"user\":\"pi\",\"password\":\"no\"}" | grep -q 'Wrong user' || fail "not an administrator, wrong password"
raw /api/plugin-job "{$D,\"user\":\"locked\",\"password\":\"!\"}" | grep -q 'Wrong user' || fail "locked account"
raw /api/plugin-job "{$D,\"user\":\"nologin\",\"password\":\"pw\"}" | grep -q 'Wrong user' || fail "nologin account"
raw /api/plugin-job "{$D,\"user\":\"x\",\"password\":\"pw\"}" | grep -q 'Wrong user' || fail "unknown user"
raw /api/plugin-job "{$D,\"user\":\"opencreator\",\"password\":\"pw\"}" | grep -q 'Too many' || fail "rate limit"
[ -d "$TMP/plugins/demo" ] && [ ! -e "$TMP/job/log" ] || fail "something ran without a login"
kill $PID; wait $PID 2>/dev/null || true; start_server
raw /api/plugin-job "{$D,\"user\":\"adm\",\"password\":\"pà\\\"\\\\w\"}" | grep -q '"success":true' || fail "password with accents and quotes"
for _ in $(seq 1 50); do J=$(curl -s $B/api/plugin-job); echo "$J" | grep -q '"running":false' && break; echo "$J" | grep -q '\]: ' && raw /api/plugin-job/input '{"text":"\u0003"}' >/dev/null; sleep 0.1; done
grep -rq 'pw\|pà' "$TMP/job" && fail "password left on disk"
echo "PASS login"

mock() { curl -fsS -X POST http://127.0.0.1:17125/test/$1; }
for a in '"install","id":"demo"' '"install-url","url":"https://x.com/a"' '"update","id":"demo"' '"force-update","id":"demo"' '"remove","id":"demo"' '"remove-all","id":"demo"'; do
    mock printing; post /api/plugin-job "{\"action\":$a}" | grep -q 'is printing' || fail "printing: $a"
    mock paused;   post /api/plugin-job "{\"action\":$a}" | grep -q 'is printing' || fail "paused: $a"
    mock idle; mock gcode; post /api/plugin-job "{\"action\":$a}" | grep -q 'Klipper is busy' || fail "gcode running: $a"
    mock idle; mock probe; post /api/plugin-job "{\"action\":$a}" | grep -q 'Klipper is busy' || fail "manual probe: $a"
    mock idle
done
echo "PASS blocked while printing or calibrating"

post /api/plugin-job '{"action":"update","id":"demo"}' | grep -q '"success":true' || fail "start"
post /api/plugin-job '{"action":"update","id":"demo"}' | grep -q 'still running' || fail "one job at a time"
wait_for() { for _ in $(seq 1 50); do curl -s $B/api/plugin-job | grep -q "$1" && return 0; sleep 0.1; done; fail "waiting for $1"; }
wait_for 'opencreatorsbc.local\]: '
post /api/plugin-job/input '{"text":"my-sbc"}' | grep -q '"success":true' || fail "answer"
wait_for 'Password: '
post /api/plugin-job/input '{"text":"s3cret"}' >/dev/null
wait_for '"running":false'
J=$(curl -s $B/api/plugin-job)
echo "$J" | grep -q 'host=my-sbc pwlen=6' || fail "answers read"
echo "$J" | grep -q 's3cret' && fail "password echoed"
echo "$J" | grep -q '"exit_code":3' || fail "exit code"
echo "$J" | grep -q '"job":"update demo"' || fail "meta"
echo "PASS terminal job"

mkdir -p "$TMP/plugins/slow"
post /api/plugin-job '{"action":"update","id":"slow"}' >/dev/null
wait_for 'opencreatorsbc.local\]: '
post /api/plugin-job/input '{"text":"\u0003"}' >/dev/null
wait_for '"running":false'
curl -s $B/api/plugin-job | grep -q '"exit_code":130' || fail "ctrl+c"
echo "PASS ctrl+c"

# a plugin that only our own list has: oc-plugin does not know its ID, so by its repository
mkdir -p "$TMP/plugins/api-server"
printf '{"plugins":[{"id":"oc-ours","name":"Ours","url":"https://github.com/pappicio/oc-ours.git"}]}' > "$TMP/plugins/api-server/api-server_my_plugins.json"
post /api/plugin-job '{"action":"install","id":"oc-ours"}' >/dev/null
wait_for 'action install https://github.com/pappicio/oc-ours.git'
post /api/plugin-job/input '{"text":"\u0003"}' >/dev/null
wait_for '"running":false'
mkdir "$TMP/plugins/api-server/scripts"
printf '#!/bin/sh\nprintf "SBC IP address: " > /dev/tty; read -r a < /dev/tty; echo "adding $a"\n' > "$TMP/plugins/api-server/scripts/add-sbc.sh"
raw /api/plugin-job '{"action":"add-sbc"}' | grep -q 'need_login' || fail "add-sbc without login"
post /api/plugin-job '{"action":"add-sbc"}' >/dev/null
wait_for 'SBC IP address: '
post /api/plugin-job/input '{"text":"192.168.1.9"}' >/dev/null
wait_for 'adding 192.168.1.9'
wait_for '"running":false'
echo "PASS add SBC"
rm -r "$TMP/plugins/api-server"
echo "PASS install from our own list"

# the job survives a restart of the server, and the port is free again
post /api/plugin-job '{"action":"install","id":"demo"}' >/dev/null
wait_for 'opencreatorsbc.local\]: '
kill $PID; wait $PID 2>/dev/null || true
OC_MOONRAKER_HOST=127.0.0.1 OC_MOONRAKER_PORT=17125 OC_API_BASE_DIR="$TMP/base" OC_API_DASHBOARD_DIR="$TMP/frontend" \
OC_API_PLUGIN_DIR="$TMP/plugins" OC_API_PLUGIN_CATALOG="$TMP/catalog.json" OC_API_PLUGIN_MANAGER="$TMP/oc-plugin" \
OC_API_PLUGIN_LOGS="$TMP/logs" OC_API_JOB_DIR="$TMP/job" "$ROOT/native/build/api-server-native" >"$TMP/server2.log" 2>&1 & PID=$!
for _ in $(seq 1 50); do curl -fsS $B/api/status >/dev/null 2>&1 && break; sleep 0.1; done
curl -fsS $B/api/status >/dev/null || { cat "$TMP/server2.log"; fail "server could not restart (port held by the job?)"; }
curl -s $B/api/plugin-job | grep -q '"running":true' || fail "job lost on restart"
post /api/plugin-job/input '{"text":""}' >/dev/null; sleep 0.3
post /api/plugin-job/input '{"text":"x"}' >/dev/null
wait_for '"running":false'
curl -s $B/api/plugin-job | grep -q 'host=default' || fail "answers after restart"
echo "PASS job survives server restart"
mkdir -p "$TMP/plugins/daemon"
post /api/plugin-job '{"action":"update","id":"daemon"}' >/dev/null
wait_for 'opencreatorsbc.local\]: '
post /api/plugin-job/input '{"text":""}' >/dev/null; sleep 0.3
post /api/plugin-job/input '{"text":""}' >/dev/null
wait_for '"running":false'
curl -s $B/api/plugin-job | grep -q '"exit_code":3' || fail "job with a background service"
post /api/plugin-job '{"action":"update","id":"demo"}' | grep -q '"success":true' || fail "next job after a background service"
wait_for 'opencreatorsbc.local\]: '
post /api/plugin-job/input '{"text":"\u0003"}' >/dev/null
wait_for '"running":false'
echo "PASS job ends even if a service keeps the terminal"
echo "ALL JOB TESTS PASSED"
