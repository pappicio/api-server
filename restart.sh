#!/opt/bin/sh
set -eu

exec /opt/bin/oc-plugin restart api-server api-server
