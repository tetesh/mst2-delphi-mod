#!/bin/sh
SD=${1:-/sdc1}
SD=${SD%/}
[ -n "$SD" ] || exit 2
exec /bin/sh "$SD/installer/entry.sh" "$SD"
