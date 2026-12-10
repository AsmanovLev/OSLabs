#!/bin/sh
set -u
here=$(cd -- "$(dirname -- "$0")" && pwd)
make -C "$here" -s || exit 1
exec "$here/monitor"
