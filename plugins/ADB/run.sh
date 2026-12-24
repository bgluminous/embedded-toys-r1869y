#!/bin/sh
D=$(dirname "$0")
export LD_LIBRARY_PATH="$D/LIB:/lib:/usr/lib"
exec "$D/adbd"
