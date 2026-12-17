#!/bin/sh
set -u

here=$(cd -- "$(dirname -- "$0")" && pwd)
PORT=${1:-12345}

make -C "$here" -s || exit 1
echo "сервер слушает порт $PORT; Ctrl-C или kill -TERM для выхода"
exec "$here/server" "$PORT"
