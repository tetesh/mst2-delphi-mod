#!/bin/sh
# Run the production route-binding worker with deterministic iAP2/QNX API doubles.
set -eu
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [new-directory-for-raw-records]" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source_tree=$(CDPATH= cd -- "$here/../.." && pwd)
if [ "$#" -eq 1 ]; then
    mkdir -- "$1"
    out=$(CDPATH= cd -- "$1" && pwd)
else
    out=$(mktemp -d "${TMPDIR:-/tmp}/route-binding.XXXXXX")
    trap 'rm -rf -- "$out"' EXIT
fi
cd "$source_tree"
flags='-std=c11 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all'
cc $flags -I"$here/route_binding_shim" -D__QNXNTO__ -Dopen=fixture_open -Dunlink=fixture_unlink \
    -Ddlopen=fixture_dlopen -Ddlsym=fixture_dlsym -Dclock_gettime=fixture_clock \
    -Dnanosleep=fixture_sleep -Dpthread_cond_wait=fixture_wait -c src/carplay/route_binding.c -o "$out/binding.o"
cc $flags -I"$here/route_binding_shim" -Isrc/carplay -Isrc/common \
    "$here/route_session_test.c" "$out/binding.o" -o "$out/binding"
for scenario in rekey new-build connect-race pending-rekey overlap; do
    mkdir "$out/$scenario"
    "$out/binding" "$out/$scenario" "$scenario"
done
