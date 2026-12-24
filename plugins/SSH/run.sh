#!/bin/sh
D=$(dirname "$0")
mkdir -p /tmp/run
exec "$D/dropbear" -F -p 22 -P /tmp/run/dropbear.pid -r "$D/dropbear_ed25519_host_key"
