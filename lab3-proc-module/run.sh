#!/bin/sh
set -eu

cd "$(dirname "$0")"
MOD=tsulab
PROC=/proc/$MOD

if [ "$(id -u)" -ne 0 ]; then
	echo "== нужен root, перезапуск через sudo"
	exec sudo "$0" "$@"
fi

KDIR=${KDIR:-/lib/modules/$(uname -r)/build}
export KDIR
make

cleanup() {
	if lsmod | grep -q "^$MOD "; then
		rmmod "$MOD" || true
	fi
}
trap cleanup EXIT INT TERM

echo "== insmod $MOD.ko"
if ! insmod "./$MOD.ko"; then
	echo "insmod не удался: это ядро не поддерживает загрузку модулей" >&2
	exit 1
fi

echo "== dmesg | tail (загрузка)"
dmesg | tail -n 3

echo "== cat $PROC"
cat "$PROC"

echo "== rmmod $MOD"
rmmod "$MOD"
trap - EXIT INT TERM

echo "== dmesg | tail (выгрузка)"
dmesg | tail -n 3
