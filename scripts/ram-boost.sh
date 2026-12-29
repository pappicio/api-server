#!/bin/sh
# ram-boost.sh off|back: the kernel of the Creator 5 answers to fragmented memory by keeping whole blocks of 64 MB free (the
# "watermark boost", on a PC 2 MB): the RAM in use jumps from 25% to 40 or 53% with no program using it, and the file cache is
# thrown away for nothing. Off at every start of the API Server, because a restart of the printer puts it back.
# Only two numbers of the kernel are written: no program is stopped, during a print too. A kernel without them is left alone.
VM="${OC_VM_DIR:-/proc/sys/vm}"; F="$VM/watermark_boost_factor"; M="$VM/min_free_kbytes"; OLD="${OC_BOOST_OLD:-/tmp/.oc-watermark-boost}"
[ -w "$F" ] || exit 0
NOW="$(cat "$F")"
case "$1" in
    off)
        [ "$NOW" != 0 ] || exit 0                       # done already, by us or by OpenCreator
        echo 0 > "$F" || exit 0
        echo "$NOW" > "$OLD"
        K="$(cat "$M")" && echo "$K" > "$M"             # the same value again: the blocks kept until now are given back
        echo "[API Server] Memory: the 64 MB blocks of the kernel are off (watermark_boost_factor $NOW -> 0)" ;;
    back)
        [ -s "$OLD" ] && [ "$NOW" = 0 ] || exit 0       # only if it was us
        cat "$OLD" > "$F"; rm -f "$OLD" ;;
esac
exit 0
