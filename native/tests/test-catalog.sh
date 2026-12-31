#!/bin/sh
# The catalog comes from oc-plugin's downloaded copy (plugins/.catalog.json)
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d); PID=
trap 'kill $PID 2>/dev/null || true; rm -rf "$TMP"' EXIT INT TERM
mkdir -p "$TMP/base" "$TMP/plugins/oc-one" "$TMP/plugins/mine"
printf '{"id":"oc-one","name":"One","version":"1.0"}' > "$TMP/plugins/oc-one/opencreator-plugin.json"
printf '{"id":"mine","name":"Mine","version":"1.0"}' > "$TMP/plugins/mine/opencreator-plugin.json"
printf '#!/bin/sh\nexit 0\n' > "$TMP/oc-plugin"; chmod +x "$TMP/oc-plugin"
python3 - "$TMP/plugins/.catalog.json" <<'PY'
import json, sys
long = "caff\u00e8 \u2019 \U0001f384 " + "x" * 900 + " end"
json.dump({"plugins": [
    {"id": "oc-one", "name": "One", "url": "https://github.com/x/oc-one.git", "description": long, "official": False, "requires": {}},
    {"id": "oc-two", "name": "Two", "url": "https://github.com/x/oc-two.git", "note": long, "official": True, "requires": {}}]},
    open(sys.argv[1], "w"), indent=2)
PY
OC_API_BASE_DIR="$TMP/base" OC_API_PLUGIN_DIR="$TMP/plugins" OC_API_PLUGIN_MANAGER="$TMP/oc-plugin" OC_MOONRAKER_PORT=1 \
"$ROOT/native/build/api-server-native" >/dev/null 2>&1 & PID=$!
for _ in $(seq 1 50); do curl -fsS http://127.0.0.1:8765/api/status >/dev/null 2>&1 && break; sleep 0.1; done
curl -fsS http://127.0.0.1:8765/api/plugins > "$TMP/p.json"; curl -fsS http://127.0.0.1:8765/api/plugins/report > "$TMP/r.json"
python3 - "$TMP" <<'PY'
import json, sys
p = open(sys.argv[1] + "/p.json", encoding="utf-8").read(); r = open(sys.argv[1] + "/r.json", encoding="utf-8").read()
json.loads(p); json.loads(r)
long = "caff\u00e8 \u2019 \U0001f384 " + "x" * 900 + " end"
assert "oc-two" in p + r, "available plugin missing"
assert long in json.dumps(json.loads(p), ensure_ascii=False) + json.dumps(json.loads(r), ensure_ascii=False), "text cut or garbled"
open("/dev/stderr", "w").write("") 
PY
echo "PASS catalog"
kill $PID; wait $PID 2>/dev/null || true
# api-server_my_plugins.json: what the catalog does not have is added, what it has (ID or repository) stays as it is there
python3 - "$TMP" <<'PY'
import json, sys
json.dump({"plugins": [
    {"id": "oc-two", "name": "Ours", "url": "https://github.com/pappicio/oc-two.git"},
    {"id": "other-id", "name": "Ours", "url": "https://github.com/X/oc-one"},
    {"id": "mine", "name": "Mine", "url": "https://github.com/pappicio/mine.git", "description": "installed"},
    {"id": "oc-new", "name": "New", "author": "pappicio", "url": "https://github.com/pappicio/oc-new.git", "note": "n"},
    {"id": "oc-soc", "name": "Soc", "url": "https://github.com/pappicio/oc-soc.git", "requires": {"modes": ["soc"]}}]},
    open(sys.argv[1] + "/my.json", "w"), indent=2)
PY
# the manager of this test writes down what it is asked
printf '#!/bin/sh\necho "$@" >> "%s/asked"\n' "$TMP" > "$TMP/oc-plugin"
run() {
    OC_API_MY_PLUGINS="$TMP/my.json" OC_API_BASE_DIR="$TMP/base" OC_API_PLUGIN_DIR="$TMP/plugins" OC_API_PLUGIN_MANAGER="$TMP/oc-plugin" OC_MOONRAKER_PORT=1 \
    "$ROOT/native/build/api-server-native" >/dev/null 2>&1 & PID=$!
    for _ in $(seq 1 50); do curl -fsS http://127.0.0.1:8765/api/status >/dev/null 2>&1 && break; sleep 0.1; done
    curl -fsS http://127.0.0.1:8765/api/plugins/report > "$TMP/r.json"
}
run
python3 - "$TMP" <<'PY'
import json, sys
r = json.load(open(sys.argv[1] + "/r.json", encoding="utf-8"))
p = {x["id"]: x for x in r["plugins"]}
assert len(p) == len(r["plugins"]) and sorted(p) == ["mine", "oc-new", "oc-one", "oc-soc", "oc-two"], sorted(p)
assert p["oc-two"]["name"] == "Two" and not p["oc-two"]["own"] and p["oc-two"]["official"], "the catalog comes first"
assert p["oc-new"]["own"] and not p["oc-new"]["installed"] and p["oc-new"]["url"].endswith("pappicio/oc-new.git")
assert [p[i]["source"] for i in ("oc-one", "oc-two", "oc-new", "mine")] == ["unofficial", "official", "own", "own"]
assert p["mine"]["installed"] and p["mine"]["catalog"] and r["catalogOk"]
PY
kill $PID; wait $PID 2>/dev/null || true
rm "$TMP/plugins/.catalog.json"
run
python3 - "$TMP" <<'PY'
import json, sys
r = json.load(open(sys.argv[1] + "/r.json", encoding="utf-8"))
assert {"oc-new", "other-id", "oc-two"} <= {x["id"] for x in r["plugins"]}, "our list alone"
PY
echo "PASS own plugins"
