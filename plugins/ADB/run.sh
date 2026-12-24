#!/bin/sh
D=$(dirname "$0")
export LD_LIBRARY_PATH="$D/LIB:/lib:/usr/lib"
L=/tmp/log/plugin-adb.log
mkdir -p /tmp/log
: > "$L"
log() { echo "$(date '+%Y-%m-%d %H:%M:%S') adb: $*" >> "$L"; }
rm -f /tmp/adb.log
ln -s "$L" /tmp/adb.log 2>/dev/null
log "starting $D/adbd"
if [ -e /dev/android_adb ]; then
    log "/dev/android_adb ready"
else
    log "WARN /dev/android_adb missing (USB gadget not ready?)"
fi
"$D/adbd" >/dev/null 2>&1 &
pid=$!
log "adbd started pid=$pid"
trap 'log "stopping adbd pid=$pid"; kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; log "adbd stopped"; exit 0' TERM INT
prev=""
while kill -0 "$pid" 2>/dev/null; do
    st=$(cat /sys/class/android_usb/android0/state 2>/dev/null)
    if [ -n "$st" ] && [ "$st" != "$prev" ]; then
        log "usb gadget state=$st"
        prev="$st"
    fi
    sleep 2
done
wait "$pid"
rc=$?
log "adbd exited rc=$rc"
exit "$rc"
