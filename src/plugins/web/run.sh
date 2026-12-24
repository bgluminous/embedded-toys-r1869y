#!/bin/sh
D=$(dirname "$0")
exec "$D/webd" -p 80
