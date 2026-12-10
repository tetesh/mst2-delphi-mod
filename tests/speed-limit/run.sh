#!/bin/sh
set -eu

output=$1
shift
mkdir -p "$output"
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

"${CC:-cc}" -std=c99 -O2 -Wall -Wextra -Werror -pedantic \
    -I "$root/src/video/speed-limit" \
    "$root/src/video/speed-limit/speed_limit.c" \
    "$root/tests/speed-limit/test_speed_limit.c" \
    -o "$output/test_speed_limit"
"$output/test_speed_limit" "$@"

"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic -DAID10_SPEED_LIMIT=1 \
    -I "$root/src/common" "$root/tests/speed-limit/test_speed_lease.c" \
    -o "$output/test_speed_lease"
"$output/test_speed_lease"
