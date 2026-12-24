#!/bin/sh
D=$(dirname "$0")
export FRPC_UI="$D/ui.html"
exec "$D/frpc"
