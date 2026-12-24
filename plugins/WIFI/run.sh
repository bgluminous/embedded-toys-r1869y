#!/bin/sh
D=$(dirname "$0")
export WM_WPA="$D/wpa_supplicant"
export WM_UI="$D/ui.html"
export LD_LIBRARY_PATH="$D/LIB:/lib:/usr/lib"
exec "$D/wifi-manage"
