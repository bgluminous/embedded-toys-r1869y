#!/bin/sh
# udhcpc hook script for the WiFi STA interface.
#   $1 = deconfig | bound | renew | leasefail | nak | ...
# env: interface ip subnet router dns broadcast lease ...

IFACE="$interface"
RESOLV=/tmp/resolv.conf

case "$1" in
deconfig)
    # link went down / lease lost: drop address and default route
    ifconfig "$IFACE" 0.0.0.0 2>/dev/null
    route del default 2>/dev/null
    ;;
bound|renew)
    ifconfig "$IFACE" "$ip" netmask "${subnet:-255.255.255.0}" broadcast "${broadcast:-$ip}" up
    if [ -n "$router" ]; then
        route del default 2>/dev/null
        for r in $router; do
            route add default gw "$r" dev "$IFACE" 2>/dev/null && break
        done
    fi
    : > "$RESOLV"
    for d in $dns; do
        echo "nameserver $d" >> "$RESOLV"
    done
    ;;
esac
exit 0
