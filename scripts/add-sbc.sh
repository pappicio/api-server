#!/bin/sh
# "Add SBC" of the dashboard, for a Raspberry, an Orange Pi, a mini PC, an old notebook with Linux: everything the SBC needs for these plugins (oc-plugin manager, Mode Monitor) is
# installed there over SSH, and what is missing or old here too. By hand:  sh scripts/add-sbc.sh
# Afterwards the API Server finds the SBC by itself, with OpenCreator's link.
set -u
HERE="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
OC_PEER_OUT="$(mktemp)" || exit 1
OC_PEER_KEEP=1; export OC_PEER_OUT OC_PEER_KEEP       # one password for the two steps
trap 'rm -f "$OC_PEER_OUT"' EXIT
sh "$HERE/oc-peer.sh" soc
PEER="$(sed -n 's/^PEER=//p' "$OC_PEER_OUT")"
sh "$HERE/oc-link.sh"                                 # it also closes the SSH connection
case "$PEER" in
    yes) echo; echo "The SBC is ready. Close this window: its plugins appear within a minute." ;;
    no) echo; echo "Nothing was added." ;;
    *) echo; echo "ERROR: the SBC was not added, see the messages above."; exit 1 ;;
esac
