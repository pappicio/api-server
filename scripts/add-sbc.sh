#!/bin/sh
# "Add SBC" of the dashboard: everything the SBC needs for these plugins (oc-plugin manager, Mode Monitor, mDNS) is
# installed there over SSH, and what is missing or old here too. By hand:  sh scripts/add-sbc.sh
# Afterwards the API Server finds the SBC by itself, by its name opencreatorsbc.local.
set -u
HERE="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
OC_PEER_OUT="$(mktemp)" || exit 1
OC_PEER_KEEP=1; export OC_PEER_OUT OC_PEER_KEEP       # one password for the two steps
trap 'rm -f "$OC_PEER_OUT"' EXIT
sh "$HERE/oc-peer.sh" soc
PEER="$(sed -n 's/^PEER=//p' "$OC_PEER_OUT")"
sh "$HERE/oc-link.sh"                                 # tunneled mode only; it also closes the SSH connection
case "$PEER" in
    yes) echo; echo "The SBC is ready. Close this window: its plugins appear within a minute." ;;
    no) echo; echo "Nothing was added." ;;
    *) echo; echo "ERROR: the SBC was not added, see the messages above."; exit 1 ;;
esac
